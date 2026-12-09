# -----------------------------------------------------------------------------
# Zephyr-80 platform build configuration (declarative only).
#
# Included by the top-level Makefile.
# The CPU board uses the LS612 DAT mapper. These are the platform include roots.

KOS_PLATFORM_DIR := platform/zephyr80

KOS_PLATFORM_ASFLAGS = -Iabi -Iplatform/zephyr80/public \
                           -Iplatform/zephyr80/private
KOS_PLATFORM_CFLAGS  = -I abi -I kernel/include -I drivers/include \
                           -I formats/include -I platform/zephyr80/public \
                           -I platform/zephyr80/private

# Size preference for the constrained nucleus and resident MOD tiers.
KOS_SDCC_OPT := --opt-code-size --max-allocs-per-node 50000
