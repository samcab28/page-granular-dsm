#!/bin/sh
# Build and test on Linux x86_64 (reference environment), also under emulation on Apple Silicon.
set -e
cd "$(dirname "$0")/.."
docker build --platform linux/amd64 -t soa-p3 .
docker run --rm --platform linux/amd64 soa-p3
