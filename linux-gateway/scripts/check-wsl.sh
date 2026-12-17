#!/usr/bin/env bash
# Quick check: are Buildroot's host dependencies installed, and does sudo need a password?
miss=""
for p in build-essential libncurses-dev bc cpio unzip rsync wget file git python3 perl patch; do
  dpkg -s "$p" >/dev/null 2>&1 || miss="$miss $p"
done
echo "missing:${miss:- none}"
sudo -n true 2>/dev/null && echo "sudo: no password needed" || echo "sudo: needs password"
echo "cpus: $(nproc)"; df -h ~ | tail -1; free -g | sed -n 2p
