FROM ubuntu:26.04
ARG SDK_VERSION=0.3.0
# Pin the compiler series; fail rather than silently changing the target ABI.
RUN apt-get update && apt-get install -y --no-install-recommends \
    sdcc='4.5.0*' make python3 python3-pil ca-certificates curl xz-utils sudo \
    libgl1 libgl1-mesa-dri \
    && sdcc --version | head -1 | grep -F '4.5.0' \
    && rm -rf /var/lib/apt/lists/*
COPY build/kos-sdk.tar.gz /tmp/kos-sdk.tar.gz
COPY build/zephyr80-mame.tar.xz /tmp/zephyr80-mame.tar.xz
RUN mkdir -p /opt/kos-sdk /opt/kos-mame \
    && tar -xzf /tmp/kos-sdk.tar.gz -C /opt/kos-sdk --strip-components=1 \
    && tar -xJf /tmp/zephyr80-mame.tar.xz -C /opt/kos-mame --strip-components=1 \
    && test "$(cut -d ' ' -f 1 /opt/kos-sdk/VERSION)" = "$SDK_VERSION" \
    && test -x /opt/kos-mame/mamepbitz \
    && test -s /opt/kos-mame/konaos.bin \
    && test -s /opt/kos-mame/konaos.map \
    && test -s /opt/kos-mame/konaos-desktop.bin \
    && test -f /opt/kos-mame/plugins/konaos/init.lua \
    && rm /tmp/kos-sdk.tar.gz /tmp/zephyr80-mame.tar.xz
ENV KOS_SDK_ROOT=/opt/kos-sdk \
    KOS_MAME=/opt/kos-mame/mamepbitz \
    KOS_FLASH=/opt/kos-mame/konaos.bin \
    KOS_OSMAP=/opt/kos-mame/konaos.map \
    KOS_MAME_PLUGINS=/opt/kos-mame/plugins \
    KOS_MAME_ARGS="-video soft" \
    DISPLAY=:1
CMD ["sleep", "infinity"]
