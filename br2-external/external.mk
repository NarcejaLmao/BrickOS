include $(sort $(wildcard $(BR2_EXTERNAL_BRICKOS_PATH)/package/*/*.mk))

# The kernel's sunxi DTS Makefile lists board.dtb, but the source tree has no
# board.dts, so "make all" fails. Drop the entry only while the file is missing.
define BRICKOS_LINUX_DROP_MISSING_BOARD_DTB
	if [ ! -f $(@D)/arch/arm64/boot/dts/sunxi/board.dts ]; then \
		$(SED) 's/\bboard\.dtb\b//g' $(@D)/arch/arm64/boot/dts/sunxi/Makefile; \
	fi
endef
LINUX_PRE_BUILD_HOOKS += BRICKOS_LINUX_DROP_MISSING_BOARD_DTB
