CC ?= gcc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror -DHAVE_ADJTIMEX -ffunction-sections -fdata-sections
LDFLAGS ?= -Wl,--gc-sections
HTML ?= ../../web/sfp-dashboard.html
SRCS := main.c collect_sys.c collect_pon.c json_fmt.c sntp.c http.c

.PHONY: all clean host-san
all: sfp-telem

dashboard_gz.h: $(HTML) embed_html.sh
	sh ./embed_html.sh "$(HTML)" dashboard_gz.h

sfp-telem: $(SRCS) telem.h odi_hw.h dashboard_gz.h
	$(CC) $(CFLAGS) $(SRCS) $(LDFLAGS) -o $@

host-san: dashboard_gz.h
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Werror -DHAVE_ADJTIMEX -fsanitize=address,undefined -fno-omit-frame-pointer $(SRCS) -o sfp-telem-san

clean:
	rm -f sfp-telem sfp-telem-san dashboard_gz.h
