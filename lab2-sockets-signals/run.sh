#!/bin/sh
cd "$(dirname "$0")"
make
./server ${1:-12345}
