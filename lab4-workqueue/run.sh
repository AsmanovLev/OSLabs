#!/bin/sh
cd "$(dirname "$0")"
make
insmod tsulab_work.ko
cat /proc/tsulab
sleep 3
cat /proc/tsulab
dmesg | tail -n 10
rmmod tsulab_work
dmesg | tail -n 5
