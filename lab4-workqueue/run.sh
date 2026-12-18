#!/bin/sh
cd "$(dirname "$0")"
make
insmod tsulab_work.ko
cat /proc/tsulab
echo "start 2" > /proc/tsulab
sleep 1
cat /proc/tsulab
echo "cancel" > /proc/tsulab
cat /proc/tsulab
dmesg | tail -n 15
rmmod tsulab_work
dmesg | tail -n 5
