#!/bin/bash
# usage: play.sh secs shotframes   (taps through the menus and the intro; headless run of game/TFK_PC.exe)
cd "D:/Speedrunning/Projects/TFK PC Port"
T="800-840:128,22,1200-1240:128,23,1600-1640:128,78"; for f in $(seq 2400 150 12000); do T="$T,$f-$((f+14)):128,96"; done
S=$1; shift
PC_HEADLESS=1 PC_SECS=$S PC_SHOTS=$1 PC_SHOTDIR=scratch/shots PC_TOUCH="$T" game/TFK_PC.exe 2>&1 | grep -E "main\]|fault|data|dma" | tail -3
