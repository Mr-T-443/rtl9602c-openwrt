CC ?= gcc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror -DHAVE_ADJTIMEX -ffunction-sections -fdata-sections
LDFLAGS ?= -Wl,--gc-sections
SRCS := main.c config.c collect_sys.c collect_pon.c json_fmt.c sntp.c mqtt.c cmd.c

.PHONY: all clean host-san
all: sfp-telem

sfp-telem: $(SRCS) telem.h odi_hw.h
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) -o $@

host-san:
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Werror -DHAVE_ADJTIMEX -fsanitize=address,undefined -fno-omit-frame-pointer $(SRCS) -o sfp-telem-san

clean:
	rm -f sfp-telem sfp-telem-san
