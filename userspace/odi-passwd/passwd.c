/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Minimal read-only-SquashFS-safe `passwd` for RTL9602C OpenWrt images.
 * Atomically updates /var/config/shadow (0600, fsync + rename) with SHA-512
 * ($6$) crypt hashes, or clears/locks/unlocks root (-d / -l / -u), without
 * touching read-only /etc/passwd.
 */
#define _GNU_SOURCE
#include <crypt.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#define DEFAULT_SHADOW_PATH "/var/config/shadow"
#define PW_MAX 128
#define SHADOW_MAX 4096

enum pw_action {
	ACT_SET = 0,
	ACT_DELETE = 1,
	ACT_LOCK = 2,
	ACT_UNLOCK = 3
};

struct pw_opts {
	enum pw_action act;
	const char *alg_prefix;
	const char *user;
};

static void wipe_buf(void *p, size_t n)
{
	volatile unsigned char *b = (volatile unsigned char *)p;

	while (n--)
		*b++ = 0;
}

static const char *shadow_path(void)
{
	const char *env = getenv("ODI_SHADOW_PATH");

	return (env && env[0]) ? env : DEFAULT_SHADOW_PATH;
}

static const char *alg_to_prefix(const char *alg)
{
	if (strcmp(alg, "sha256") == 0)
		return "$5$";
	if (strcmp(alg, "md5") == 0)
		return "$1$";
	return "$6$";
}

static bool parse_args(int argc, char **argv, struct pw_opts *o)
{
	int opt;

	o->act = ACT_SET;
	o->alg_prefix = "$6$";
	o->user = "root";
	while ((opt = getopt(argc, argv, "a:dlu")) != -1) {
		if (opt == 'a')
			o->alg_prefix = alg_to_prefix(optarg);
		else if (opt == 'd')
			o->act = ACT_DELETE;
		else if (opt == 'l')
			o->act = ACT_LOCK;
		else if (opt == 'u')
			o->act = ACT_UNLOCK;
		else
			return false;
	}
	if (optind < argc)
		o->user = argv[optind];
	return strcmp(o->user, "root") == 0;
}

static bool read_pw_line(const char *prompt, char *out, size_t cap)
{
	struct termios oldt, newt;
	bool is_tty = isatty(STDIN_FILENO) != 0;
	char *res;
	size_t n;

	fputs(prompt, stderr);
	fflush(stderr);
	if (is_tty && tcgetattr(STDIN_FILENO, &oldt) == 0) {
		newt = oldt;
		newt.c_lflag &= (tcflag_t)~ECHO;
		(void)tcsetattr(STDIN_FILENO, TCSANOW, &newt);
	}
	res = fgets(out, (int)cap, stdin);
	if (is_tty) {
		(void)tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
		fputc('\n', stderr);
	}
	if (!res)
		return false;
	n = strcspn(out, "\r\n");
	out[n] = '\0';
	return true;
}

static bool make_salt(const char *prefix, char *setting, size_t cap)
{
	static const char b64[] =
		"./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
	uint8_t rnd[16];
	int fd, i;
	ssize_t n;
	size_t plen = strlen(prefix);

	if (plen + 18 >= cap)
		return false;
	fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	n = read(fd, rnd, sizeof(rnd));
	close(fd);
	if (n != (ssize_t)sizeof(rnd))
		return false;
	memcpy(setting, prefix, plen);
	for (i = 0; i < 16; i++)
		setting[plen + (size_t)i] = b64[rnd[i] & 63U];
	setting[plen + 16] = '$';
	setting[plen + 17] = '\0';
	return true;
}

static bool try_crypt(const char *pw, const char *pref, char *out, size_t cap)
{
	char setting[32];
	const char *h;

	if (!make_salt(pref, setting, sizeof(setting)))
		return false;
	h = crypt(pw, setting);
	if (!h || h[0] != '$' || strlen(h) >= cap)
		return false;
	strcpy(out, h);
	return true;
}

static bool hash_password(const char *pw, const char *pref, char *out, size_t cap)
{
	static const char *const fallbacks[3] = { "$6$", "$5$", "$1$" };
	int i;

	if (!pw[0]) {
		out[0] = '\0';
		return true;
	}
	if (try_crypt(pw, pref, out, cap))
		return true;
	for (i = 0; i < 3; i++) {
		if (try_crypt(pw, fallbacks[i], out, cap))
			return true;
	}
	return false;
}

static bool read_current_root_hash(const char *path, char *out, size_t cap)
{
	char buf[SHADOW_MAX];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;
	char *p, *c1, *c2;

	out[0] = '\0';
	if (fd < 0)
		return false;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return false;
	buf[n] = '\0';
	p = strstr(buf, "root:");
	if (!p || (p != buf && p[-1] != '\n'))
		return false;
	c1 = p + 5;
	c2 = strchr(c1, ':');
	if (!c2 || (size_t)(c2 - c1) >= cap)
		return false;
	memcpy(out, c1, (size_t)(c2 - c1));
	out[c2 - c1] = '\0';
	return true;
}

static size_t build_shadow_text(const char *path, const char *new_hash, char *out, size_t cap)
{
	char old_buf[SHADOW_MAX];
	size_t olen;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n = 0;
	char *p, *nl;

	if (fd >= 0) {
		n = read(fd, old_buf, sizeof(old_buf) - 1);
		close(fd);
	}
	old_buf[n > 0 ? n : 0] = '\0';
	olen = (size_t)snprintf(out, cap, "root:%s:0:0:99999:7:::\n", new_hash);
	for (p = old_buf; *p && olen + 2 < cap; p = nl + 1) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = '\0';
		if (p[0] && strncmp(p, "root:", 5) != 0)
			olen += (size_t)snprintf(out + olen, cap - olen, "%s\n", p);
		if (!nl)
			break;
	}
	return olen;
}

static bool write_shadow_atomic(const char *path, const char *new_hash)
{
	char out_buf[SHADOW_MAX];
	char tmp_path[256];
	size_t olen = build_shadow_text(path, new_hash, out_buf, sizeof(out_buf));
	int fd;

	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", path, (long)getpid());
	fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0)
		return false;
	(void)fchmod(fd, 0600);
	if (write(fd, out_buf, olen) != (ssize_t)olen || fsync(fd) != 0) {
		close(fd);
		(void)unlink(tmp_path);
		return false;
	}
	close(fd);
	if (rename(tmp_path, path) != 0) {
		(void)unlink(tmp_path);
		return false;
	}
	return true;
}

static bool compute_new_hash(const struct pw_opts *o, const char *path, char *hash, size_t cap)
{
	char cur[256], pw1[PW_MAX], pw2[PW_MAX];
	bool ok;

	if (o->act == ACT_DELETE) {
		hash[0] = '\0';
		return true;
	}
	if (o->act == ACT_LOCK) {
		strcpy(hash, "!");
		return true;
	}
	if (o->act == ACT_UNLOCK) {
		(void)read_current_root_hash(path, cur, sizeof(cur));
		snprintf(hash, cap, "%s", (cur[0] == '!') ? cur + 1 : cur);
		return true;
	}
	fprintf(stderr, "Changing password for %s\n", o->user);
	if (!read_pw_line("New password: ", pw1, sizeof(pw1)) ||
	    !read_pw_line("Retype password: ", pw2, sizeof(pw2))) {
		wipe_buf(pw1, sizeof(pw1));
		wipe_buf(pw2, sizeof(pw2));
		return false;
	}
	ok = strcmp(pw1, pw2) == 0 && hash_password(pw1, o->alg_prefix, hash, cap);
	if (strcmp(pw1, pw2) != 0)
		fputs("passwd: passwords do not match\n", stderr);
	wipe_buf(pw1, sizeof(pw1));
	wipe_buf(pw2, sizeof(pw2));
	return ok;
}

int main(int argc, char **argv)
{
	struct pw_opts opts;
	char new_hash[256];
	const char *path = shadow_path();

	if (!parse_args(argc, argv, &opts)) {
		fputs("Usage: passwd [-a sha512|sha256|md5] [-d|-l|-u] [root]\n", stderr);
		return 1;
	}
	if (!compute_new_hash(&opts, path, new_hash, sizeof(new_hash)))
		return 1;
	if (!write_shadow_atomic(path, new_hash)) {
		fprintf(stderr, "passwd: failed to update %s: %s\n", path, strerror(errno));
		wipe_buf(new_hash, sizeof(new_hash));
		return 1;
	}
	wipe_buf(new_hash, sizeof(new_hash));
	fprintf(stderr, "passwd: password for %s updated\n", opts.user);
	return 0;
}
