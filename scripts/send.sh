#!/usr/bin/env bash
# Sends one synthetic ADT^A01 over MLLP and prints the ACK.
# Usage: scripts/send.sh [host] [port]
set -euo pipefail

host="${1:-localhost}"
port="${2:-2575}"

msg=$'MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261220103000||ADT^A01^ADT_A01|MSG00001|P|2.5.1\r'
msg+=$'EVN|A01|20261220103000\r'
msg+=$'PID|1||123456^^^HOSP^MR||DOE^JANE^A||19800115|F\r'
msg+=$'PV1|1|I|4WEST^401^A\r'

printf '\x0b%s\x1c\x0d' "$msg" | nc -w 2 "$host" "$port" | tr '\r' '\n'
