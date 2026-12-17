/*
 * Static plugin dispatcher for uhttpd on targets without a shared libc/dlopen.
 * Replaces uhttpd/plugin.c when linking uhttpd_ubus statically.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "uhttpd.h"
#include "plugin.h"

static LIST_HEAD(plugins);

#ifdef HAVE_UBUS
extern struct uhttpd_plugin uhttpd_ubus_plugin;
#endif

static const struct uhttpd_ops ops = {
	.dispatch_add = uh_dispatch_add,
	.path_match = uh_path_match,
	.create_process = uh_create_process,
	.get_process_vars = uh_get_process_vars,
	.http_header = uh_http_header,
	.client_error = uh_client_error,
	.request_done = uh_request_done,
	.chunk_write = uh_chunk_write,
	.chunk_printf = uh_chunk_printf,
	.urlencode = uh_urlencode,
	.urldecode = uh_urldecode,
};

static struct uhttpd_plugin *find_static_plugin(const char *name)
{
#ifdef HAVE_UBUS
	if (!strcmp(name, "uhttpd_ubus.so"))
		return &uhttpd_ubus_plugin;
#endif
	return NULL;
}

int uh_plugin_init(const char *name)
{
	struct uhttpd_plugin *p = find_static_plugin(name);

	if (!p) {
		fprintf(stderr, "Static uhttpd plugin '%s' not built in\n", name);
		return -ENOENT;
	}

	list_add(&p->list, &plugins);
	return p->init(&ops, &conf);
}

void uh_plugin_post_init(void)
{
	struct uhttpd_plugin *p;

	list_for_each_entry(p, &plugins, list)
		if (p->post_init)
			p->post_init();
}
