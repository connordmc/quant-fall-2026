#!/usr/bin/env bash
# One CPU Stoikov contestant, pointed at an exchange on this or another machine.
# Needs only a C++ compiler: the model parameters are committed (cpu-stoikov/params/).
#
#   EXCHANGE=192.168.1.53:9000 NAME=laptop2 cpu-stoikov/scripts/contestant.sh
#
#   EXCHANGE  exchange address ip:port (default 127.0.0.1:9000)
#   NAME      shown on the scoreboard; must differ between contestants (default: this host's name)
#   PARAMS    model parameters (default cpu-stoikov/params/INTC_2012-06-21.hex)
#   DURATION  seconds before the contestant exits on its own (default 3600; Ctrl-C works too)
#   DELAY_NS  artificial handicap per decision, for testing the judging (default 0)
#   FLAGS     extra flags, e.g. "--core 2 --busy-poll 50 --kernel-ts --mlock" on tuned Linux
set -euo pipefail
cd "$(dirname "$0")/.."
EXCHANGE=${EXCHANGE:-127.0.0.1:9000}
NAME=${NAME:-$(hostname -s | cut -c1-25)}
PARAMS=${PARAMS:-$PWD/params/INTC_2012-06-21.hex}
DURATION=${DURATION:-3600}; DELAY_NS=${DELAY_NS:-0}
make -s build/stoikov_trader
echo "contestant $NAME -> exchange $EXCHANGE (waits up to 60 s for it to answer)"
exec ./build/stoikov_trader --name "$NAME" --exchange "$EXCHANGE" --params "$PARAMS" \
    --duration "$DURATION" --delay-ns "$DELAY_NS" ${FLAGS:-}
