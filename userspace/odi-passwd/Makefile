CC ?= gcc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections
LDFLAGS ?= -Wl,--gc-sections
LDLIBS ?= -lcrypt

.PHONY: all clean host-san
all: odi-passwd

odi-passwd: passwd.c
	$(CC) $(CFLAGS) passwd.c $(LDFLAGS) $(LDLIBS) -o $@

host-san:
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer passwd.c $(LDLIBS) -o odi-passwd-san

clean:
	rm -f odi-passwd odi-passwd-san
