#pragma once

#include "CoreMinimal.h"

namespace EasyDD
{
	/** Must match the plugin name; SML uses it as the config file name (Configs/EasyDDConfig.cfg). */
	inline constexpr const TCHAR* ModReference = TEXT("EasyDDConfig");

	/** Mod Configuration asset, created by Tools/create_config_asset.py. */
	inline constexpr const TCHAR* ConfigClassPath = TEXT("/EasyDDConfig/EasyDDConfiguration.EasyDDConfiguration_C");

	/** Keys in the configuration's root section. Changing these renames the values in users' config files. */
	inline constexpr const TCHAR* KeyUploadSpeedMultiplier = TEXT("UploadSpeedMultiplier");
	inline constexpr const TCHAR* KeyStackLimitMultiplier = TEXT("StackLimitMultiplier");
	inline constexpr const TCHAR* KeyBatchDepotNetworkUpdates = TEXT("BatchDepotNetworkUpdates");
	inline constexpr const TCHAR* KeyAllowExtremeMultipliers = TEXT("AllowExtremeMultipliers");
	/** Integer: upload-to-depot slots added to every player's inventory, on top of the ones research gives. */
	inline constexpr const TCHAR* KeyExtraUploadSlots = TEXT("ExtraUploadSlots");
	/** Host switch: whether players may use auto-upload. */
	inline constexpr const TCHAR* KeyAllowAutoUpload = TEXT("AllowAutoUpload");
	/** Each player's own switch (never the host's, never mirrored for admins): also move listed items they already carry. */
	inline constexpr const TCHAR* KeyAutoUploadExistingItems = TEXT("AutoUploadExistingItems");
	/** Dedicated servers only, hidden in the Mods menu: lets server admins change the settings from their own Mods menu. */
	inline constexpr const TCHAR* KeyAllowAdminMenuChanges = TEXT("AllowAdminMenuChanges");
}
