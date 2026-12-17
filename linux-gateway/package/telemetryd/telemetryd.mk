################################################################################
#
# telemetryd - our own package. The source lives in this repository
# (src/telemetryd), so SITE_METHOD is "local": no download needed.
#
################################################################################

TELEMETRYD_VERSION = 1.0
TELEMETRYD_SITE = $(BR2_EXTERNAL_FREERTOS_LINUX_IOT_GATEWAY_PATH)/src/telemetryd
TELEMETRYD_SITE_METHOD = local
TELEMETRYD_LICENSE = MIT
TELEMETRYD_DEPENDENCIES = mosquitto sqlite

define TELEMETRYD_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(TARGET_CONFIGURE_OPTS) -C $(@D) telemetryd
endef

define TELEMETRYD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/telemetryd $(TARGET_DIR)/usr/bin/telemetryd
endef

$(eval $(generic-package))
