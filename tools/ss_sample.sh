#!/bin/bash
# Once a second, the PC side of every TCP connection to the console's BitTorrent port or from the seeders' ports:
# cwnd, rtt, unacked, retransmits, the window the console advertises (snd_wnd), and what limited the sender.
while true; do
  echo "== $(date +%H:%M:%S)"
  ss -tinH dst ${XBDM_HOST:-192.168.1.118} 2>/dev/null | paste - - | grep -E ":6881\b|:699[0-9]\b" \
    | grep -oE "^[^ ]+ +[^ ]+ +[^ ]+ +[^ ]+|rtt:[^ ]+|cwnd:[0-9]+|unacked:[0-9]+|retrans:[^ ]+|rwnd_limited:[^ ]+|sndbuf_limited:[^ ]+|busy:[^ ]+|delivery_rate [^ ]+|snd_wnd:[0-9]+|app_limited|bytes_acked:[0-9]+" | tr '\n' ' '
  echo
  sleep 1
done
