BRICKOS_LAUNCHER_VERSION = 0.1
BRICKOS_LAUNCHER_SITE = $(BR2_EXTERNAL_BRICKOS_PATH)/package/brickos-launcher/launcher
BRICKOS_LAUNCHER_SITE_METHOD = local
BRICKOS_LAUNCHER_LICENSE = MIT
BRICKOS_LAUNCHER_LICENSE_FILES = LICENSE
BRICKOS_LAUNCHER_DEPENDENCIES = sdl2 sdl2_image
BRICKOS_LAUNCHER_INSTALL_IMAGES = YES
BRICKOS_LAUNCHER_FILES = $(BR2_EXTERNAL_BRICKOS_PATH)/package/brickos-launcher/files

define BRICKOS_LAUNCHER_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu11 -o $(@D)/brickos-ui $(@D)/src/brickos-ui.c \
		`$(STAGING_DIR)/usr/bin/sdl2-config --cflags --libs` \
		$(TARGET_LDFLAGS) -lSDL2_image -lm -lpthread
endef

# Rootfs: boot script and the two mount points
define BRICKOS_LAUNCHER_INSTALL_TARGET_CMDS
	$(INSTALL) -d $(TARGET_DIR)/usr/brickos $(TARGET_DIR)/mnt/ROMS
	$(INSTALL) -D -m 0755 $(BRICKOS_LAUNCHER_FILES)/S99brickos $(TARGET_DIR)/etc/init.d/S99brickos
endef

# Contents of the squashfs partition (packed by post-image.sh)
define BRICKOS_LAUNCHER_INSTALL_IMAGES_CMDS
	$(INSTALL) -D -m 0755 $(@D)/brickos-ui $(BINARIES_DIR)/userland/bin/brickos-ui
	$(INSTALL) -D -m 0755 $(BRICKOS_LAUNCHER_FILES)/brickos-session $(BINARIES_DIR)/userland/bin/brickos-session
endef

$(eval $(generic-package))
