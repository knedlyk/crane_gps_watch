#! /bin/bash -xeu
source ${srcdir}/common.sh

expect_exit 1 "$bin" --flash-firmware
expect_exit 1 "$bin" --allow-cross-flash
expect_exit 1 "$bin" --firmware missing.fw2 --allow-cross-flash
expect_exit 1 "$bin" --firmware-backup backup.bin
expect_exit 1 "$bin" --firmware ""
expect_exit 1 "$bin" --firmware missing.fw2 --flash-firmware
expect_exit 1 "$bin" --firmware missing.fw2 --epo ""
expect_exit 1 "$bin" --firmware missing.fw2 --device auto
expect_exit 1 "$bin" --firmware missing.fw2 --firmware-backup backup.bin
# A correctly sized but invalid FW2 must fail without accessing a watch.
dd if=/dev/zero of=unknown.fw2 bs=151808 count=1
expect_exit 1 "$bin" --firmware unknown.fw2
test ! -e backup.bin
