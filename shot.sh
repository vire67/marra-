#!/bin/sh
# usage: shot.sh <args> <out.png>
export WINEPREFIX=$HOME/workspace/echoguard-native/.wine WINEDEBUG=-all
mkdir -p "$WINEPREFIX"
Xvfb :99 -screen 0 1280x900x24 &
XVFB=$!
export DISPLAY=:99
sleep 1
wine Marra.exe $1 >.wine.log 2>&1 &
WPID=$!
sleep 10
ffmpeg -y -loglevel error -f x11grab -video_size 1280x900 -i :99 -frames:v 1 "$2"
kill $WPID 2>/dev/null
wineserver -k 2>/dev/null
kill $XVFB 2>/dev/null
ls -lh "$2"
