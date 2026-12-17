#!/bin/sh
# Runs after the root filesystem is assembled, before the image is made.
# $1 = target directory. Make sure scripts are executable and have Unix
# line endings even if they were edited on Windows.
set -e
TARGET="$1"
for f in "$TARGET"/etc/init.d/S*lin* "$TARGET"/var/www/cgi-bin/*; do
    [ -f "$f" ] || continue
    sed -i 's/\r$//' "$f"
    chmod 0755 "$f"
done
sed -i 's/\r$//' "$TARGET/etc/mosquitto/mosquitto.conf"
