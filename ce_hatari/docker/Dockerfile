# ce-hatari-builder - builds the patched Hatari + the CE device object. Same Debian as the host, so the binary runs there.
FROM debian:bookworm
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake pkg-config python3 \
        libsdl2-dev zlib1g-dev libpng-dev libreadline-dev \
    && rm -rf /var/lib/apt/lists/*
