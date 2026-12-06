#!/bin/sh
# Prints the hardware/software configuration of this run (stored next to the results).
echo "date_utc=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
echo "kernel=$(uname -srm)"
echo "cc=$(${CC:-cc} --version | head -1)"
if [ "$(uname -s)" = Darwin ]; then
  echo "cpu=$(sysctl -n machdep.cpu.brand_string)"; echo "cores=$(sysctl -n hw.ncpu)"
  echo "mem_bytes=$(sysctl -n hw.memsize)"
else
  echo "cpu=$(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | sed 's/^ //')"; echo "cores=$(nproc)"
  echo "mem_kb=$(awk '/MemTotal/{print $2}' /proc/meminfo)"
fi
echo "transport=tcp-loopback"
