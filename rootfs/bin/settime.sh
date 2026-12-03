#!/bin/sh
# Pone la hora: rdate (RFC 868) y, si falla, cabecera Date de HTTP
rdate -s time.nist.gov 2>/dev/null && exit 0
d=$(wget -S -O /dev/null http://www.google.com 2>&1 | sed -n 's/^ *Date: //p' | head -1)
[ -n "$d" ] && date -u -s "$(echo "$d" | awk '{print $4"-"$3"-"$2" "$5}' | sed 's/Jan/01/;s/Feb/02/;s/Mar/03/;s/Apr/04/;s/May/05/;s/Jun/06/;s/Jul/07/;s/Aug/08/;s/Sep/09/;s/Oct/10/;s/Nov/11/;s/Dec/12/')" >/dev/null
