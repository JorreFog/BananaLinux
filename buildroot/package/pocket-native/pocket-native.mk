################################################################################
#
# pocket-native
#
################################################################################

# Pocket Native's handheld program for BananaOS (no games), made by tools/pocket-native/make-runtime.sh from upstream's
# release tag with BananaOS's RG DS Plus toolchain, published as a release asset on Bananalinux/pocket-native (Pocket Native's fork:
# the zip the Store's "pocketnative" entry installs too). Bump the version with the Store entry and the .hash.
POCKET_NATIVE_VERSION = 0.6.1
POCKET_NATIVE_SOURCE = pocket-native-bananaos-$(POCKET_NATIVE_VERSION)-aarch64.zip
POCKET_NATIVE_SITE = https://github.com/Bananalinux/pocket-native/releases/download/pocketnative-v$(POCKET_NATIVE_VERSION)
POCKET_NATIVE_LICENSE = MIT
POCKET_NATIVE_LICENSE_FILES = LICENSE THIRD_PARTY_LICENSES.txt

define POCKET_NATIVE_EXTRACT_CMDS
	$(UNZIP) -d $(@D)/zip $(POCKET_NATIVE_DL_DIR)/$(POCKET_NATIVE_SOURCE)
	mv $(@D)/zip/pocket-native/* $(@D)/ && rm -rf $(@D)/zip
endef

define POCKET_NATIVE_INSTALL_TARGET_CMDS
	$(INSTALL) -d $(TARGET_DIR)/usr/share/pocket-native
	cp -a $(@D)/pocket-native $(@D)/power.sh $(@D)/titles $(@D)/VERSION $(@D)/SOURCE.txt $(@D)/LICENSE \
		$(@D)/CREDITS.md $(@D)/OFL.txt $(@D)/THIRD_PARTY_LICENSES.txt $(TARGET_DIR)/usr/share/pocket-native/
	chmod 0755 $(TARGET_DIR)/usr/share/pocket-native/pocket-native $(TARGET_DIR)/usr/share/pocket-native/power.sh
endef

$(eval $(generic-package))
