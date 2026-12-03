#!/bin/bash
# Mide fps reales que llegan a la laptop en cada modo de la webcam (v4l2-ctl, sin decodificar)
dev=$(v4l2-ctl --list-devices | grep -A1 Jesurun | tail -1 | tr -d '\t')
for m in "MJPG 640 480" "MJPG 1280 720" "YUYV 640 480" "YUYV 1280 720" "NV12 640 480" "NV12 1280 720"; do set -- $m
  r=$(timeout 40 v4l2-ctl -d $dev --set-fmt-video=width=$2,height=$3,pixelformat=$1 --stream-mmap=4 --stream-count=${N:-40} --stream-to=/dev/null 2>&1 | grep -o "[0-9.]* fps" | tail -1)
  echo "  $1 ${2}x$3 -> ${r:-sin cuadros}"; done
