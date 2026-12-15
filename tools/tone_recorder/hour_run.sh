#!/bin/bash
# Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
# SPDX-License-Identifier: MIT
#
# A long run of the board against the controller host (README.md beside this file): the board's tones
# recorded and checked on the host by tonewatch, and every minute the host's gPTP port facing the board
# (ioreg), the host's aborted Pdelay exchanges (its gPTP kernel log), the board's own figures over its
# console, and, when PEER_SSH is set, a linuxptp peer's port state by pmc (read only). avbdiagnose
# snapshots at the start, the middle and the end.
#
# hour_run.sh <minutes> <out dir>
#
# Settings, from the environment:
#   PORT       the host's interface cabled to the board (default en17)
#   DEVICE     the board's audio device as the host names it (default "AVB Audio IO")
#   CONSOLE    the board's console (default /dev/cu.usbmodem1203)
#   PEER_SSH   an ssh target running linuxptp to read with pmc, or empty for none
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
MIN=${1:-60}
D=$2
PORT=${PORT:-en17}
DEVICE=${DEVICE:-AVB Audio IO}
CONSOLE=${CONSOLE:-/dev/cu.usbmodem1203}
PEER_SSH=${PEER_SSH:-}
mkdir -p "$D"
board() { python3 "$HERE/serial_cmd.py" "$CONSOLE" "$@"; }

diag() {
    avbdiagnose --no-enumeration --no-coreaudio > "$D/avbdiagnose-$1.log" 2>&1
    local f
    f=$(grep -o "/tmp/avbdiagnose-[^ ]*\.bz2" "$D/avbdiagnose-$1.log" | tail -1)
    mkdir -p "$D/avbdiagnose-$1"
    tar -xjf "$f" -C "$D/avbdiagnose-$1" && rm -f "$f"
}

ports() {
    ioreg -l -w0 -r -c IOTimeSyncEthernetPort | sed -E 's/^[ |]+//' |
        awk '/^\+-o IOTimeSyncEthernetPort/{n++} {print n"\t"$0}'
}

port_minute() {
    ports | awk -F'\t' -v port="$PORT" '{lines[$1]=lines[$1]"\n"$2}
        END{for (k in lines) if (lines[k] ~ "\"InterfaceName\" = \"" port "\"") {print lines[k]; exit}}' |
        grep -E '"(ASCapable|MeasuringPDelay|LinkPropagationDelay|TransmittedSyncCounter|TransmittedAnnounceCounter|TransmittedPDelayRequestCounter|ReceivedPDelayResponseCounter|ReceivedPDelayResponseFollowUpCounter|ReceivedPDelayRequestCounter|TransmittedPDelayResponseCounter|RawDelayExceededCounter|AllowedLostResponsesExceededCounter|PortRole|GrandmasterID|RemoteClockIdentity)"' |
        sed 's/^/host /'
}

board_minute() {
    board 3 "eth gptp" "eth offsets" "eth pdelay" "entity streams" "entity media" "eth cpu" "eth wake" "eth lse" | tr -d '\r' |
        grep -E 'asCapable|link delay|steps|calibrated|offset|pdelay answers|turnaround|^output|^input|stream port|^packets|^stream|packet run|^cpu|^wakes|^work|LSE|captures|rate change'
}

peer_minute() {
    [ -n "$PEER_SSH" ] || return 0
    ssh -n -o BatchMode=yes -o ConnectTimeout=8 "$PEER_SSH" \
        'sudo /usr/sbin/pmc -u -b 0 -t 1 "GET PORT_DATA_SET" "GET PORT_DATA_SET_NP" "GET TIME_STATUS_NP" | grep -E "portState|peerMeanPathDelay|asCapable|gmIdentity|master_offset"' 2>&1 |
        sed 's/^/peer /'
}

(log stream --predicate 'sender == "IOgPTPPlugin" OR sender == "IOTimeSyncFamily"' --style compact > "$D/hostlog.txt" 2>&1 &)
diag start
ports > "$D/ports-start.txt"
board 2 "eth offsets" "eth wake" "eth cpu" "eth lse" "eth pdelay" > /dev/null # clears the figures cleared on read
(nohup "$HERE/tonewatch" "$DEVICE" $((MIN * 60)) "$D/audio" > "$D/tonewatch.log" 2>&1 &)
t0=$(date +%s)
: > "$D/minutes.txt"
for i in $(seq 1 "$MIN"); do
    while [ "$(date +%s)" -lt $((t0 + 60 * i)) ]; do sleep 0.5; done
    {
        echo "T $(date +%s) minute $i"
        port_minute
        echo "host aborts $PORT total $(grep -c "$PORT.*Aborting" "$D/hostlog.txt")"
        board_minute
        peer_minute
        echo "audio seconds $(wc -l < "$D/audio/seconds.txt" | tr -d ' ') glitch lines $(wc -l < "$D/audio/glitches.txt" | tr -d ' ')"
    } >> "$D/minutes.txt"
    if [ "$i" -eq $((MIN / 2)) ]; then
        diag middle
        ports > "$D/ports-middle.txt"
    fi
done
sleep 30
diag end
ports > "$D/ports-end.txt"
pkill -f "log stream --predicate sender == \"IOgPTPPlugin\""
echo "RUN-DONE $(date +%s)" >> "$D/minutes.txt"
