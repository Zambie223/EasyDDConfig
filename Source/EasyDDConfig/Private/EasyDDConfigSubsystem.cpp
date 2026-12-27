#include "EasyDDConfigSubsystem.h"

#include "EasyDDAutoUploadSubsystem.h"
#include "EasyDDConfigConstants.h"
#include "EasyDDConfigLog.h"
#include "EasyDDConfigMath.h"
#include "EasyDDConfigRCO.h"
#include "EasyDDInventory.h"
#include "EasyDDLayoutGuard.h"
#include "EasyDDNetworkBatcher.h"
#include "EasyDDUploadBooster.h"

#include "Buildables/FGCentralStorageContainer.h"
#include "Configuration/ConfigManager.h"
#include "Configuration/ModConfiguration.h"
#include "Configuration/Properties/ConfigPropertyBool.h"
#include "Configuration/Properties/ConfigPropertyFloat.h"
#include "Configuration/Properties/ConfigPropertyInteger.h"
#include "Configuration/Properties/ConfigPropertySection.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FGCentralStorageSettings.h"
#include "FGCentralStorageSubsystem.h"
#include "FGCharacterPlayer.h"
#include "FGChatManager.h"
#include "FGInventoryComponent.h"
#include "FGPlayerController.h"
#include "FGPlayerSettings.h"
#include "FGUnlockSubsystem.h"
#include "GameFramework/PlayerState.h"
#include "Server/FGDSAuthenticationTypes.h"
#include "Resources/FGItemDescriptor.h"
#include "UObject/UObjectIterator.h"
#include "Misc/FileHelper.h"
#include "Misc/OutputDeviceNull.h"
#include "Misc/Paths.h"
#include "Net/UnrealNetwork.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Subsystem/SubsystemActorManager.h"
#include "TimerManager.h"

namespace
{
	using namespace EasyDD::Math;

	/** Debounce for Mod Options changes; sliders and spinboxes fire once per step. */
	constexpr float ConfigChangeDebounceSeconds = 0.25f;

	/** How often the server checks that nothing else overwrote the settings defaults. */
	constexpr float WatchdogIntervalSeconds = 5.0f;

	/** Delay before a client writes one status snapshot to its log (lets replication settle). */
	constexpr float ClientStatusDelaySeconds = 10.0f;

	/** The game's own values, captured once per process before this mod writes anything. */
	struct FVanillaState
	{
		bool bCaptured = false;
		FVanillaValues Values;
	};
	FVanillaState GVanilla;

	UFGCentralStorageSettings* GetSettings()
	{
		return GetMutableDefault<UFGCentralStorageSettings>();
	}

	/**
	 * The mod writes the depot settings' fields and binds the research delegate directly, so their positions are compiled
	 * in. If a game patch moved them, the mod stays inactive (vanilla values) instead of writing the wrong memory.
	 * Checked once per process.
	 */
	bool CoreLayoutMatches()
	{
		static const bool bMatches =
			EasyDD::Layout::Matches(UFGCentralStorageSettings::StaticClass(), sizeof(UFGCentralStorageSettings),
				{ EASYDD_FIELD(UFGCentralStorageSettings, mDefaultTimeToUpload), EASYDD_FIELD(UFGCentralStorageSettings, mMaxTimeToUploadPercentageDecrease),
				  EASYDD_FIELD(UFGCentralStorageSettings, mDefaultItemStackLimit) }, TEXT("Easy DD Config (upload speed and stack settings)"))
			&& EasyDD::Layout::Matches(AFGUnlockSubsystem::StaticClass(), sizeof(AFGUnlockSubsystem),
				{ EASYDD_FIELD(AFGUnlockSubsystem, mOnCentralStorageItemStackLimitUnlocked) }, TEXT("Easy DD Config (upload speed and stack settings)"));
		return bMatches;
	}

	void CaptureVanillaOnce()
	{
		if (GVanilla.bCaptured)
		{
			return;
		}
		if (!CoreLayoutMatches())
		{
			GVanilla.bCaptured = true; // Values stay zero, so IsValid() is false and nothing is ever written
			return;
		}
		const UFGCentralStorageSettings* Settings = GetSettings();
		GVanilla.Values.TimeToUpload = Settings->mDefaultTimeToUpload;
		GVanilla.Values.MaxTimeToUploadPercentageDecrease = Settings->mMaxTimeToUploadPercentageDecrease;
		GVanilla.Values.ItemStackLimit = Settings->mDefaultItemStackLimit;
		GVanilla.bCaptured = true;

		if (GVanilla.Values.IsValid())
		{
			UE_LOG(LogEasyDDConfig, Log, TEXT("Captured vanilla depot settings: %.4f s/item (%.2f items/min), max research decrease %.2f%%, %d stack(s) base"),
				GVanilla.Values.TimeToUpload, ItemsPerMinute(GVanilla.Values.TimeToUpload),
				GVanilla.Values.MaxTimeToUploadPercentageDecrease, GVanilla.Values.ItemStackLimit);
		}
		else
		{
			UE_LOG(LogEasyDDConfig, Error, TEXT("Vanilla depot settings look invalid (%.4f s/item, %.2f%%, %d stacks). Easy DD Config will not change anything."),
				GVanilla.Values.TimeToUpload, GVanilla.Values.MaxTimeToUploadPercentageDecrease, GVanilla.Values.ItemStackLimit);
		}
	}

	void RestoreVanilla()
	{
		if (!GVanilla.bCaptured || !GVanilla.Values.IsValid())
		{
			return;
		}
		UFGCentralStorageSettings* Settings = GetSettings();
		Settings->mDefaultTimeToUpload = GVanilla.Values.TimeToUpload;
		Settings->mDefaultItemStackLimit = GVanilla.Values.ItemStackLimit;
		// mMaxTimeToUploadPercentageDecrease is never written by this mod.
	}

	/**
	 * Extra upload slots write UFGPlayerSettings::mDefaultUploadSlots directly and move inventory stacks, so both layouts
	 * are compiled in. If either differs, extra upload slots stay off (the rest of the mod is unaffected). Checked once.
	 */
	bool UploadSlotsLayoutMatches()
	{
		static const bool bMatches =
			EasyDD::Layout::Matches(UFGPlayerSettings::StaticClass(), sizeof(UFGPlayerSettings),
				{ EASYDD_FIELD(UFGPlayerSettings, mDefaultUploadSlots) }, TEXT("Extra upload slots"))
			&& EasyDD::Layout::PlayerTypesMatch()
			&& EasyDD::Inventory::TypesMatch();
		return bMatches;
	}

	/** The game's own upload slot base (0 in 1.2.5.1; research adds the 5 slots), captured once per process before any write. */
	struct FVanillaSlots
	{
		bool bCaptured = false;
		int32 Base = 0;
	};
	FVanillaSlots GVanillaSlots;

	bool CaptureVanillaSlotsOnce()
	{
		if (!UploadSlotsLayoutMatches())
		{
			return false;
		}
		if (!GVanillaSlots.bCaptured)
		{
			GVanillaSlots.Base = FMath::Max(GetMutableDefault<UFGPlayerSettings>()->mDefaultUploadSlots, 0);
			GVanillaSlots.bCaptured = true;
			UE_LOG(LogEasyDDConfig, Log, TEXT("Captured vanilla upload slot base: %d (research adds its slots on top)"), GVanillaSlots.Base);
		}
		return true;
	}

	void RestoreVanillaSlots()
	{
		if (GVanillaSlots.bCaptured && UploadSlotsLayoutMatches())
		{
			GetMutableDefault<UFGPlayerSettings>()->mDefaultUploadSlots = GVanillaSlots.Base;
		}
	}

	FString SlotOwnerLabel(const AFGCharacterPlayer* Player)
	{
		const APlayerState* State = Player ? Player->GetPlayerState() : nullptr;
		return State ? State->GetPlayerName() : (Player ? FString::Printf(TEXT("%s (offline)"), *Player->GetName()) : FString(TEXT("?")));
	}

	const TCHAR* NetModeName(const UWorld* World)
	{
		if (!World)
		{
			return TEXT("no world");
		}
		switch (World->GetNetMode())
		{
		case NM_Standalone: return TEXT("single player");
		case NM_DedicatedServer: return TEXT("dedicated server");
		case NM_ListenServer: return TEXT("listen server (host)");
		case NM_Client: return TEXT("client");
		default: return TEXT("unknown");
		}
	}

	UConfigProperty* FindProperty(UConfigPropertySection* Section, const FString& Key, FString* OutCanonicalKey = nullptr)
	{
		if (!Section)
		{
			return nullptr;
		}
		for (const TPair<FString, TObjectPtr<UConfigProperty>>& Pair : Section->SectionProperties)
		{
			if (Pair.Key.Equals(Key, ESearchCase::IgnoreCase))
			{
				if (OutCanonicalKey)
				{
					*OutCanonicalKey = Pair.Key;
				}
				return Pair.Value;
			}
		}
		return nullptr;
	}

	UConfigPropertyFloat* FindFloatProperty(UConfigPropertySection* Section, const FString& Key, FString* OutCanonicalKey = nullptr)
	{
		return Cast<UConfigPropertyFloat>(FindProperty(Section, Key, OutCanonicalKey));
	}

	UConfigPropertyBool* FindBoolProperty(UConfigPropertySection* Section, const FString& Key, FString* OutCanonicalKey = nullptr)
	{
		return Cast<UConfigPropertyBool>(FindProperty(Section, Key, OutCanonicalKey));
	}

	UConfigPropertyInteger* FindIntProperty(UConfigPropertySection* Section, const FString& Key, FString* OutCanonicalKey = nullptr)
	{
		return Cast<UConfigPropertyInteger>(FindProperty(Section, Key, OutCanonicalKey));
	}

	bool IsIntKey(const FString& Key)
	{
		return Key.Equals(EasyDD::KeyExtraUploadSlots, ESearchCase::IgnoreCase);
	}

	bool IsFloatKey(const FString& Key)
	{
		return Key.Equals(EasyDD::KeyUploadSpeedMultiplier, ESearchCase::IgnoreCase)
			|| Key.Equals(EasyDD::KeyStackLimitMultiplier, ESearchCase::IgnoreCase);
	}

	bool IsBoolKey(const FString& Key)
	{
		return Key.Equals(EasyDD::KeyBatchDepotNetworkUpdates, ESearchCase::IgnoreCase)
			|| Key.Equals(EasyDD::KeyAllowExtremeMultipliers, ESearchCase::IgnoreCase)
			|| Key.Equals(EasyDD::KeyAllowAutoUpload, ESearchCase::IgnoreCase)
			|| Key.Equals(EasyDD::KeyAutoUploadExistingItems, ESearchCase::IgnoreCase)
			|| Key.Equals(EasyDD::KeyAllowAdminMenuChanges, ESearchCase::IgnoreCase);
	}

	/** Accepts true/false, on/off, yes/no and 1/0. */
	bool ParseSwitch(const FString& Text, bool& OutValue)
	{
		for (const TCHAR* Word : {TEXT("true"), TEXT("on"), TEXT("yes"), TEXT("1")})
		{
			if (Text.Equals(Word, ESearchCase::IgnoreCase))
			{
				OutValue = true;
				return true;
			}
		}
		for (const TCHAR* Word : {TEXT("false"), TEXT("off"), TEXT("no"), TEXT("0")})
		{
			if (Text.Equals(Word, ESearchCase::IgnoreCase))
			{
				OutValue = false;
				return true;
			}
		}
		return false;
	}
}

AEasyDDConfigSubsystem::AEasyDDConfigSubsystem()
{
	ReplicationPolicy = ESubsystemReplicationPolicy::SpawnOnServer_Replicate;
	PrimaryActorTick.bCanEverTick = false;
	PrimaryActorTick.bStartWithTickEnabled = false;
	bReplicates = true;
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(1.0f);
}

AEasyDDConfigSubsystem* AEasyDDConfigSubsystem::Get(UWorld* World)
{
	if (!World)
	{
		return nullptr;
	}
	USubsystemActorManager* Manager = World->GetSubsystem<USubsystemActorManager>();
	return Manager ? Manager->GetSubsystemActor<AEasyDDConfigSubsystem>() : nullptr;
}

UConfigPropertySection* AEasyDDConfigSubsystem::GetConfigRootSection(const UWorld* World)
{
	const UGameInstance* GameInstance = World ? World->GetGameInstance() : nullptr;
	const UConfigManager* ConfigManager = GameInstance ? GameInstance->GetSubsystem<UConfigManager>() : nullptr;
	if (!ConfigManager)
	{
		return nullptr;
	}
	FConfigId ConfigId;
	ConfigId.ModReference = EasyDD::ModReference;
	return ConfigManager->GetConfigurationRootSection(ConfigId);
}

void AEasyDDConfigSubsystem::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	// REPNOTIFY_Always so a client also applies values equal to the class defaults on the initial bunch.
	DOREPLIFETIME_CONDITION_NOTIFY(AEasyDDConfigSubsystem, AppliedDefaultTimeToUpload, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(AEasyDDConfigSubsystem, AppliedDefaultItemStackLimit, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(AEasyDDConfigSubsystem, AppliedUploadMultiplier, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(AEasyDDConfigSubsystem, AppliedStackMultiplier, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME(AEasyDDConfigSubsystem, AppliedResearchStackBonus);
	DOREPLIFETIME_CONDITION_NOTIFY(AEasyDDConfigSubsystem, AppliedDefaultUploadSlots, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME(AEasyDDConfigSubsystem, AppliedExtraUploadSlots);
	DOREPLIFETIME(AEasyDDConfigSubsystem, ServerConfigExtraSlots);
	DOREPLIFETIME(AEasyDDConfigSubsystem, bServerAllowsAutoUpload);
	DOREPLIFETIME(AEasyDDConfigSubsystem, ServerConfigUpload);
	DOREPLIFETIME(AEasyDDConfigSubsystem, ServerConfigStack);
	DOREPLIFETIME(AEasyDDConfigSubsystem, bServerConfigBatching);
	DOREPLIFETIME(AEasyDDConfigSubsystem, bServerConfigExtreme);
	DOREPLIFETIME(AEasyDDConfigSubsystem, bServerAllowsAdminMenu);
	DOREPLIFETIME(AEasyDDConfigSubsystem, bServerConfigValid);
}

void AEasyDDConfigSubsystem::Init()
{
	Super::Init();

	// On the server SML calls Init() at spawn: after the save is loaded and the game's subsystems exist,
	// but before any actor's BeginPlay, so vanilla BeginPlay code already computes with our values.
	// On clients Init() runs from BeginPlay; they are handled in BeginPlay/OnRep instead.
	if (!HasAuthority())
	{
		return;
	}
	int32 UploadersInWorld = 0;
	for (TActorIterator<AFGCentralStorageContainer> It(GetWorld()); It; ++It)
	{
		++UploadersInWorld;
	}
	// Not logged: the central storage's own uploader list. Its getter is FORCEINLINE (a field offset compiled into this
	// mod, which a game patch can move), and uploaders only register in BeginPlay, so it was always 0 here anyway.
	UE_LOG(LogEasyDDConfig, Log, TEXT("Init on %s (uploaders in world: %d)"), NetModeName(GetWorld()), UploadersInWorld);
	CaptureVanillaOnce();
	BindServerDelegates();
	ApplyServer(TEXT("Init"));
}

void AEasyDDConfigSubsystem::BeginPlay()
{
	Super::BeginPlay();

	if (GetWorld() && GetWorld()->GetNetMode() != NM_DedicatedServer && EasyDD::Layout::PlayerTypesMatch())
	{
		GetWorldTimerManager().SetTimer(PreferenceTimer, this, &AEasyDDConfigSubsystem::OnLocalPreferenceCheck, 1.0f, true);
	}

	if (HasAuthority())
	{
		FTimerManager& Timers = GetWorldTimerManager();
		Timers.SetTimerForNextTick(this, &AEasyDDConfigSubsystem::OnNextTickAfterBeginPlay);
		Timers.SetTimer(WatchdogTimer, this, &AEasyDDConfigSubsystem::OnWatchdog, WatchdogIntervalSeconds, true);
	}
	else
	{
		UE_LOG(LogEasyDDConfig, Log, TEXT("BeginPlay on %s; using the host's values"), NetModeName(GetWorld()));
		ApplyReplicatedValuesLocally();
		// A dedicated server's admin gets the server's values in their menu; privilege can arrive or change later.
		if (GetWorld() && GetWorld()->GetNetMode() == NM_Client)
		{
			GetWorldTimerManager().SetTimer(AdminCheckTimer, this, &AEasyDDConfigSubsystem::OnAdminCheck, 1.0f, true);
		}
		// Clients have no console by default, so put one status snapshot in the client log for support.
		GetWorldTimerManager().SetTimer(ClientStatusTimer, this, &AEasyDDConfigSubsystem::OnClientStatusSnapshot, ClientStatusDelaySeconds, false);
	}
}

void AEasyDDConfigSubsystem::OnClientStatusSnapshot() const
{
	FOutputDeviceNull Discard; // DescribeStatus also writes every line to LogEasyDDConfig.
	DescribeStatus(Discard);
}

void AEasyDDConfigSubsystem::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (bMirroring)
	{
		StopMirroring(TEXT("left the server"));
	}
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearAllTimersForObject(this);
	}
	UnbindServerDelegates();
	if (bWroteSettings)
	{
		RestoreVanilla();
		bWroteSettings = false;
		UE_LOG(LogEasyDDConfig, Log, TEXT("World ending; restored vanilla depot settings"));
	}
	if (bWroteUploadSlots)
	{
		// Only the setting: the slot counts are saved with each character, and the game never shrinks them.
		RestoreVanillaSlots();
		bWroteUploadSlots = false;
	}
	PendingShrinkLogged.Reset();
	Super::EndPlay(EndPlayReason);
}

void AEasyDDConfigSubsystem::OnNextTickAfterBeginPlay()
{
	// Everything has begun play now. Re-bind in case the unlock subsystem was not available at Init, then apply
	// again so existing containers and the central storage subsystem pick the values up.
	BindServerDelegates();
	ApplyServer(TEXT("PostBeginPlay"));
}

void AEasyDDConfigSubsystem::ReadConfig(float& OutUploadMultiplier, float& OutStackMultiplier, const bool bLogWarnings) const
{
	OutUploadMultiplier = DefaultMultiplier;
	OutStackMultiplier = DefaultMultiplier;

	UConfigPropertySection* Root = GetConfigRootSection(GetWorld());
	if (!Root)
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("Configuration '%s' is not registered; using vanilla multipliers (1.0)"), EasyDD::ModReference);
		return;
	}

	if (const UConfigPropertyFloat* Upload = FindFloatProperty(Root, EasyDD::KeyUploadSpeedMultiplier))
	{
		OutUploadMultiplier = Upload->Value;
	}
	else
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("Config key '%s' missing or not a float; using 1.0"), EasyDD::KeyUploadSpeedMultiplier);
	}

	if (const UConfigPropertyFloat* Stack = FindFloatProperty(Root, EasyDD::KeyStackLimitMultiplier))
	{
		OutStackMultiplier = Stack->Value;
	}
	else
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("Config key '%s' missing or not a float; using 1.0"), EasyDD::KeyStackLimitMultiplier);
	}

	const float RawUpload = OutUploadMultiplier;
	const float RawStack = OutStackMultiplier;
	const bool bExtreme = ReadExtremeSetting();
	const FMultiplierBounds Bounds = FMultiplierBounds::For(bExtreme);
	const TCHAR* ExtremeHint = bExtreme ? TEXT("") : TEXT(" (Allow extreme multipliers is off)");
	// Sanitizing also rounds to one decimal place; only clamping is worth a warning.
	OutUploadMultiplier = SanitizeMultiplier(RawUpload, Bounds.MinUpload, Bounds.MaxUpload);
	OutStackMultiplier = SanitizeMultiplier(RawStack, Bounds.MinStack, Bounds.MaxStack);
	if (bLogWarnings && IsOutsideRange(RawUpload, Bounds.MinUpload, Bounds.MaxUpload))
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("%s = %f is outside %.1f-%.1f%s; using %.1f"), EasyDD::KeyUploadSpeedMultiplier, RawUpload, Bounds.MinUpload, Bounds.MaxUpload, ExtremeHint, OutUploadMultiplier);
	}
	if (bLogWarnings && IsOutsideRange(RawStack, Bounds.MinStack, Bounds.MaxStack))
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("%s = %f is outside %.1f-%.1f%s; using %.1f"), EasyDD::KeyStackLimitMultiplier, RawStack, Bounds.MinStack, Bounds.MaxStack, ExtremeHint, OutStackMultiplier);
	}
}

bool AEasyDDConfigSubsystem::ReadBatchingSetting() const
{
	if (const UConfigPropertyBool* Batching = FindBoolProperty(GetConfigRootSection(GetWorld()), EasyDD::KeyBatchDepotNetworkUpdates))
	{
		return Batching->Value;
	}
	return true;
}

bool AEasyDDConfigSubsystem::ReadExtremeSetting() const
{
	if (const UConfigPropertyBool* Extreme = FindBoolProperty(GetConfigRootSection(GetWorld()), EasyDD::KeyAllowExtremeMultipliers))
	{
		return Extreme->Value;
	}
	return false;
}

void AEasyDDConfigSubsystem::ApplySwitchSettings() const
{
	EasyDD::NetBatch::SetEnabled(ReadBatchingSetting());
	// Called on every apply and when only a switch changed, so toggling the extreme switch takes effect at once.
	EasyDD::UploadBoost::SetExtremeMode(ReadExtremeSetting());
}

int32 AEasyDDConfigSubsystem::GetLargestUploadableStackSize()
{
	// Scans the item classes loaded right now (a few ms; it runs only when settings or research change). Not cached:
	// in the main menu many item classes aren't loaded yet, and a value taken there could be too small. Only solid items
	// count: the depot holds no fluids or gases, whose "stack sizes" are much larger and would lower the cap for nothing.
	static int32 LastLogged = 0;
	int32 Largest = 1;
	FString LargestName = TEXT("none");
	for (TObjectIterator<UClass> It; It; ++It)
	{
		UClass* Class = *It;
		if (!Class->IsChildOf(UFGItemDescriptor::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
		{
			continue;
		}
		const TSubclassOf<UFGItemDescriptor> Item(Class);
		if (UFGItemDescriptor::GetForm(Item) != EResourceForm::RF_SOLID)
		{
			continue;
		}
		const int32 StackSize = UFGItemDescriptor::GetStackSize(Item);
		if (StackSize > Largest)
		{
			Largest = StackSize;
			LargestName = Class->GetName();
		}
	}
	if (Largest != LastLogged)
	{
		LastLogged = Largest;
		UE_LOG(LogEasyDDConfig, Log, TEXT("Largest stack size of a loaded solid item: %d (%s); with extreme multipliers, stack totals are limited to %d stacks per item so depot limits can't overflow"),
			Largest, *LargestName, MaxSafeTotalStacks(Largest));
	}
	return Largest;
}

void AEasyDDConfigSubsystem::ApplyServer(const TCHAR* Reason)
{
	if (!HasAuthority())
	{
		return;
	}
	ApplySwitchSettings();
	UpdateReplicatedConfig();
	ApplyUploadSlotsServer(Reason); // independent of the depot settings below, and of their layout check
	CaptureVanillaOnce();
	if (!GVanilla.Values.IsValid())
	{
		return;
	}
	const bool bExtreme = ReadExtremeSetting();

	float UploadMultiplier = DefaultMultiplier;
	float StackMultiplier = DefaultMultiplier;
	ReadConfig(UploadMultiplier, StackMultiplier);

	UFGCentralStorageSettings* Settings = GetSettings();
	const AFGUnlockSubsystem* Unlock = AFGUnlockSubsystem::Get(GetWorld());
	Settings->mDefaultTimeToUpload = ComputeDefaultTimeToUpload(GVanilla.Values.TimeToUpload, UploadMultiplier);

	// Research adds stacks on top of mDefaultItemStackLimit, so derive the bonus from the game's own getter.
	int32 ResearchBonus = 0;
	if (Unlock)
	{
		ResearchBonus = Unlock->GetCentralStorageItemStackLimit() - Settings->mDefaultItemStackLimit;
		if (ResearchBonus < 0)
		{
			UE_LOG(LogEasyDDConfig, Warning, TEXT("Research stack bonus came out negative (%d); treating it as 0. The game's stack formula may have changed."), ResearchBonus);
			ResearchBonus = 0;
		}
	}
	const int32 TotalStackCap = bExtreme ? MaxSafeTotalStacks(GetLargestUploadableStackSize()) : MaxTotalStacks;
	Settings->mDefaultItemStackLimit = ComputeDefaultItemStackLimit(GVanilla.Values.ItemStackLimit, ResearchBonus, StackMultiplier, TotalStackCap);
	bWroteSettings = true;

	AppliedDefaultTimeToUpload = Settings->mDefaultTimeToUpload;
	AppliedDefaultItemStackLimit = Settings->mDefaultItemStackLimit;
	AppliedUploadMultiplier = UploadMultiplier;
	AppliedStackMultiplier = StackMultiplier;
	AppliedResearchStackBonus = ResearchBonus;
	ForceNetUpdate();

	RefreshGameObjects();

	UE_LOG(LogEasyDDConfig, Log, TEXT("Applied (%s): upload x%.2f -> base %.4f s/item (%.2f items/min before research); stacks x%.2f -> base %d + research %d = %d (cap %d)%s"),
		Reason, UploadMultiplier, Settings->mDefaultTimeToUpload, ItemsPerMinute(Settings->mDefaultTimeToUpload),
		StackMultiplier, Settings->mDefaultItemStackLimit, ResearchBonus, Settings->mDefaultItemStackLimit + ResearchBonus, TotalStackCap,
		bExtreme ? TEXT("; extreme multipliers allowed") : TEXT(""));
}

int32 AEasyDDConfigSubsystem::ReadExtraUploadSlots(const bool bLogWarnings) const
{
	const UConfigPropertyInteger* Property = FindIntProperty(GetConfigRootSection(GetWorld()), EasyDD::KeyExtraUploadSlots);
	if (!Property)
	{
		return 0;
	}
	const bool bExtreme = ReadExtremeSetting();
	const int32 Max = MaxExtraSlotsFor(bExtreme);
	const int32 Sanitized = FMath::Clamp(Property->Value, 0, Max);
	if (bLogWarnings && Sanitized != Property->Value)
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("%s = %d is outside 0-%d%s; using %d"), EasyDD::KeyExtraUploadSlots, Property->Value, Max,
			bExtreme ? TEXT("") : TEXT(" (Allow extreme multipliers is off)"), Sanitized);
	}
	return Sanitized;
}

void AEasyDDConfigSubsystem::ApplyUploadSlotsServer(const TCHAR* Reason, const bool bLogWarnings)
{
	if (!HasAuthority() || !CaptureVanillaSlotsOnce())
	{
		return;
	}
	UFGPlayerSettings* PlayerSettings = GetMutableDefault<UFGPlayerSettings>();
	const AFGUnlockSubsystem* Unlock = AFGUnlockSubsystem::Get(GetWorld());
	// Extra slots come on top of researched ones: without any, a player would get upload slots before unlocking the depot.
	// The game's total is the base currently written plus the researched slots. Re-checked by the watchdog.
	const bool bResearched = Unlock && Unlock->GetCentralStorageNumUploadSlots() - PlayerSettings->mDefaultUploadSlots > 0;
	const int32 Extra = bResearched ? ReadExtraUploadSlots(bLogWarnings) : 0;
	const int32 Base = GVanillaSlots.Base + Extra;
	const bool bChanged = PlayerSettings->mDefaultUploadSlots != Base || AppliedDefaultUploadSlots != Base;
	PlayerSettings->mDefaultUploadSlots = Base;
	bWroteUploadSlots = true;
	AppliedDefaultUploadSlots = Base;
	AppliedExtraUploadSlots = Extra;
	if (bChanged)
	{
		ForceNetUpdate();
		UE_LOG(LogEasyDDConfig, Log, TEXT("Upload slots (%s): extra %d -> base %d (vanilla %d); with research %d per player%s"),
			Reason, Extra, Base, GVanillaSlots.Base, Unlock ? Unlock->GetCentralStorageNumUploadSlots() : -1,
			// At a save load research is read before it is loaded (dev6_restart: Init sees 0, the research handler applies
			// the extra slots ~2 s later), so the message must not claim the save has none.
			bResearched ? TEXT("") : TEXT("; no researched upload slots seen yet (or the save is still loading), so extra slots wait"));
	}
	SyncPlayerUploadSlots(Reason);
}

void AEasyDDConfigSubsystem::SyncPlayerUploadSlots(const TCHAR* Reason)
{
	UWorld* World = GetWorld();
	const AFGUnlockSubsystem* Unlock = AFGUnlockSubsystem::Get(World);
	if (!HasAuthority() || !World || !Unlock || !bWroteUploadSlots || !UploadSlotsLayoutMatches())
	{
		return;
	}
	// The game's total: research plus mDefaultUploadSlots (written above). Read live so a research unlock counts at once.
	const int32 Target = Unlock->GetCentralStorageNumUploadSlots();
	if (Target <= 0)
	{
		return; // nothing researched (or research not readable yet): never shrink anyone to zero
	}
	// The largest count this mod reached in this save (saved with it). Bigger inventories got their slots from something else.
	AEasyDDAutoUploadSubsystem* Saved = AEasyDDAutoUploadSubsystem::Get(World);
	if (Saved && AppliedExtraUploadSlots > 0)
	{
		Saved->NoteUploadSlotTotal(Target);
	}
	const int32 OwnMaximum = Saved ? Saved->GetLargestUploadSlotTotal() : 0;
	for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
	{
		AFGCharacterPlayer* Player = *It;
		if (!Player || !Player->HasActorBegunPlay() || Player->IsActorBeingDestroyed())
		{
			continue;
		}
		UFGInventoryComponent* Upload = EasyDD::Inventory::PlayerUpload(Player);
		const int32 Size = EasyDD::Inventory::NumSlots(Upload);
		if (Size < 0 || Size == Target)
		{
			PendingShrinkLogged.Remove(TWeakObjectPtr<AActor>(Player));
			continue;
		}

		if (Size < Target)
		{
			// The game's own handler grows the inventory to the total (it never shrinks; tested in the 0.4.0 spike).
			UFunction* Grow = Player->FindFunction(TEXT("OnUploadSlotsUnlocked"));
			if (Grow && Grow->ParmsSize == 0)
			{
				Player->ProcessEvent(Grow, nullptr);
			}
			const int32 After = EasyDD::Inventory::NumSlots(Upload);
			UE_LOG(LogEasyDDConfig, Log, TEXT("Upload slots (%s): %s %d -> %d (target %d)%s"), Reason, *SlotOwnerLabel(Player), Size, After, Target,
				After == Target ? TEXT("") : TEXT("; the game did not resize them (OnUploadSlotsUnlocked missing or changed?)"));
			PendingShrinkLogged.Remove(TWeakObjectPtr<AActor>(Player));
			continue;
		}

		if (Size > OwnMaximum)
		{
			continue; // not ours to remove
		}

		// Shrink. Resize() deletes whatever sits in the removed slots (spike S2: 8,426 plates gone), so empty them first:
		// into the slots that stay (they keep uploading), then into the main inventory.
		UFGInventoryComponent* Main = EasyDD::Inventory::PlayerMain(Player);
		int32 MovedWithinUpload = 0;
		int32 MovedToMain = 0;
		for (int32 Index = Size - 1; Index >= Target; --Index)
		{
			FInventoryStack Stack;
			if (!EasyDD::Inventory::GetStack(Upload, Index, Stack))
			{
				continue;
			}
			int32 Remaining = Stack.NumItems;
			for (int32 To = 0; To < Target && Remaining > 0; ++To)
			{
				FInventoryStack Part = Stack;
				Part.NumItems = Remaining;
				const int32 Added = Upload->AddStackToIndex(To, Part, /*allowPartialAdd=*/true);
				if (Added > 0)
				{
					Upload->RemoveFromIndex(Index, Added); // added first, removed second: a failed add can't lose anything
					Remaining -= Added;
					MovedWithinUpload += Added;
				}
			}
			if (Remaining > 0 && Main)
			{
				FInventoryStack Part = Stack;
				Part.NumItems = Remaining;
				const int32 Added = Main->AddStack(Part, /*allowPartialAdd=*/true);
				if (Added > 0)
				{
					Upload->RemoveFromIndex(Index, Added);
					Remaining -= Added;
					MovedToMain += Added;
				}
			}
		}

		// Keep every slot up to the last one that still holds something; the rest can go.
		int32 NewSize = Target;
		for (int32 Index = Size - 1; Index >= Target; --Index)
		{
			FInventoryStack Stack;
			if (EasyDD::Inventory::GetStack(Upload, Index, Stack))
			{
				NewSize = Index + 1;
				break;
			}
		}
		if (NewSize < Size)
		{
			Upload->Resize(NewSize);
		}
		const int32 After = EasyDD::Inventory::NumSlots(Upload);
		if (MovedWithinUpload > 0 || MovedToMain > 0 || After != Size)
		{
			UE_LOG(LogEasyDDConfig, Log, TEXT("Upload slots (%s): %s %d -> %d (target %d); moved %d item(s) into the remaining upload slots and %d into the main inventory"),
				Reason, *SlotOwnerLabel(Player), Size, After, Target, MovedWithinUpload, MovedToMain);
		}
		if (After > Target)
		{
			int32& Logged = PendingShrinkLogged.FindOrAdd(TWeakObjectPtr<AActor>(Player), -1);
			if (Logged != After)
			{
				Logged = After;
				UE_LOG(LogEasyDDConfig, Log, TEXT("Upload slots: %s keeps %d slot(s) above the new count of %d for now: they still hold items and the main inventory is full. They go as soon as they are empty (the items keep uploading)."),
					*SlotOwnerLabel(Player), After - Target, Target);
			}
		}
		else
		{
			PendingShrinkLogged.Remove(TWeakObjectPtr<AActor>(Player));
		}
	}
}

int32 AEasyDDConfigSubsystem::GetDepotStackLimit(UWorld* World)
{
	const AFGCentralStorageSubsystem* Depot = World ? AFGCentralStorageSubsystem::Get(World) : nullptr;
	const FIntProperty* Limit = FindFProperty<FIntProperty>(AFGCentralStorageSubsystem::StaticClass(), TEXT("mItemStackLimit"));
	return Depot && Limit ? Limit->GetPropertyValue_InContainer(Depot) : 0;
}

void AEasyDDConfigSubsystem::RefreshGameObjects() const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	if (AFGCentralStorageSubsystem* CentralStorage = AFGCentralStorageSubsystem::Get(World))
	{
		if (CentralStorage->HasActorBegunPlay())
		{
			CentralStorage->UpdateItemStackLimit();
		}
	}
	// Iterate the world rather than GetCentralStorageContainers(): containers register in BeginPlay, so that list can be empty early.
	for (TActorIterator<AFGCentralStorageContainer> It(World); It; ++It)
	{
		AFGCentralStorageContainer* Container = *It;
		if (Container && Container->HasActorBegunPlay() && !Container->IsActorBeingDestroyed())
		{
			Container->UpdateTimeToUpload();
		}
	}
}

void AEasyDDConfigSubsystem::BindServerDelegates()
{
	UWorld* World = GetWorld();

	UConfigPropertySection* Root = GetConfigRootSection(World);
	if (Root && BoundConfigSection.Get() != Root)
	{
		if (UConfigPropertySection* Old = BoundConfigSection.Get())
		{
			Old->OnPropertyValueChanged.RemoveDynamic(this, &AEasyDDConfigSubsystem::OnConfigValueChanged);
		}
		Root->OnPropertyValueChanged.AddUniqueDynamic(this, &AEasyDDConfigSubsystem::OnConfigValueChanged);
		BoundConfigSection = Root;
	}

	AFGUnlockSubsystem* Unlock = AFGUnlockSubsystem::Get(World);
	if (Unlock && BoundUnlockSubsystem.Get() != Unlock && CoreLayoutMatches())
	{
		if (AFGUnlockSubsystem* Old = BoundUnlockSubsystem.Get())
		{
			Old->mOnCentralStorageItemStackLimitUnlocked.RemoveDynamic(this, &AEasyDDConfigSubsystem::OnStackLimitResearched);
		}
		Unlock->mOnCentralStorageItemStackLimitUnlocked.AddUniqueDynamic(this, &AEasyDDConfigSubsystem::OnStackLimitResearched);
		BoundUnlockSubsystem = Unlock;
	}
}

void AEasyDDConfigSubsystem::UnbindServerDelegates()
{
	if (UConfigPropertySection* Section = BoundConfigSection.Get())
	{
		Section->OnPropertyValueChanged.RemoveDynamic(this, &AEasyDDConfigSubsystem::OnConfigValueChanged);
	}
	BoundConfigSection.Reset();

	if (AFGUnlockSubsystem* Unlock = BoundUnlockSubsystem.Get())
	{
		Unlock->mOnCentralStorageItemStackLimitUnlocked.RemoveDynamic(this, &AEasyDDConfigSubsystem::OnStackLimitResearched);
	}
	BoundUnlockSubsystem.Reset();
}

void AEasyDDConfigSubsystem::OnConfigValueChanged()
{
	if (!HasAuthority())
	{
		return;
	}
	GetWorldTimerManager().SetTimer(DebounceTimer, this, &AEasyDDConfigSubsystem::OnDebounceElapsed, ConfigChangeDebounceSeconds, false);
}

void AEasyDDConfigSubsystem::OnDebounceElapsed()
{
	// Focusing or committing a Mod Options box fires a change event even when nothing changed, and a small drag can
	// land on the same rounded value. Re-applying would only repeat identical writes and refreshes, so skip it.
	// Anything else that changes the depot settings (research, re-registration, other mods) has its own apply path.
	if (bWroteSettings)
	{
		float Upload = DefaultMultiplier;
		float Stack = DefaultMultiplier;
		ReadConfig(Upload, Stack, /*bLogWarnings=*/false);
		if (Upload == AppliedUploadMultiplier && Stack == AppliedStackMultiplier)
		{
			// The depot settings are unchanged; the switches are cheap to apply and log only when they flip. The raw
			// values can still differ (e.g. 50 clamped to 20), so admins' menus get them too.
			ApplySwitchSettings();
			UpdateReplicatedConfig();
			ApplyUploadSlotsServer(TEXT("Config changed")); // logs and resizes only if the slot count changed
			UE_LOG(LogEasyDDConfig, Verbose, TEXT("Config change event with unchanged multipliers (upload x%.1f, stacks x%.1f)"), Upload, Stack);
			return;
		}
	}
	ApplyServer(TEXT("Config changed"));
}

void AEasyDDConfigSubsystem::OnStackLimitResearched()
{
	ApplyServer(TEXT("Stack limit research"));
}

void AEasyDDConfigSubsystem::OnWatchdog()
{
	const UConfigPropertySection* PreviouslyBound = BoundConfigSection.Get();
	BindServerDelegates();
	if (BoundConfigSection.Get() != PreviouslyBound)
	{
		ApplyServer(TEXT("Config re-registered"));
		return;
	}
	if (bWroteUploadSlots)
	{
		if (GetMutableDefault<UFGPlayerSettings>()->mDefaultUploadSlots != AppliedDefaultUploadSlots)
		{
			UE_LOG(LogEasyDDConfig, Warning, TEXT("The upload slot base was changed by something else (%d instead of %d); re-applying"),
				GetMutableDefault<UFGPlayerSettings>()->mDefaultUploadSlots, AppliedDefaultUploadSlots);
		}
		// Also covers players who joined or respawned since, the first slot research, and shrinks waiting for slots to empty.
		ApplyUploadSlotsServer(TEXT("Watchdog"), /*bLogWarnings=*/false);
	}
	if (!bWroteSettings)
	{
		return;
	}
	const UFGCentralStorageSettings* Settings = GetSettings();
	if (!FMath::IsNearlyEqual(Settings->mDefaultTimeToUpload, AppliedDefaultTimeToUpload) || Settings->mDefaultItemStackLimit != AppliedDefaultItemStackLimit)
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("Depot settings were changed by something else (%.4f s/item, %d stacks); re-applying"),
			Settings->mDefaultTimeToUpload, Settings->mDefaultItemStackLimit);
		ApplyServer(TEXT("Watchdog"));
	}
}

void AEasyDDConfigSubsystem::OnRep_AppliedValues()
{
	ApplyReplicatedValuesLocally();
}

void AEasyDDConfigSubsystem::ApplyReplicatedValuesLocally()
{
	if (HasAuthority())
	{
		return;
	}
	// The slot base too, so anything on this machine that asks the game for the slot count gets the host's number.
	if (AppliedDefaultUploadSlots >= 0 && CaptureVanillaSlotsOnce())
	{
		UFGPlayerSettings* PlayerSettings = GetMutableDefault<UFGPlayerSettings>();
		if (PlayerSettings->mDefaultUploadSlots != AppliedDefaultUploadSlots)
		{
			PlayerSettings->mDefaultUploadSlots = AppliedDefaultUploadSlots;
			UE_LOG(LogEasyDDConfig, Log, TEXT("Using host upload slot base %d (extra %d)"), AppliedDefaultUploadSlots, AppliedExtraUploadSlots);
		}
		bWroteUploadSlots = true;
	}
	if (!(FMath::IsFinite(AppliedDefaultTimeToUpload) && AppliedDefaultTimeToUpload > 0.0f) || AppliedDefaultItemStackLimit <= 0)
	{
		return; // The host has not applied yet.
	}
	CaptureVanillaOnce();
	if (!GVanilla.Values.IsValid())
	{
		return; // this game version's depot settings differ from the build (logged once), or the vanilla values were invalid
	}
	UFGCentralStorageSettings* Settings = GetSettings();
	if (Settings->mDefaultTimeToUpload == AppliedDefaultTimeToUpload && Settings->mDefaultItemStackLimit == AppliedDefaultItemStackLimit && bWroteSettings)
	{
		return;
	}
	Settings->mDefaultTimeToUpload = AppliedDefaultTimeToUpload;
	Settings->mDefaultItemStackLimit = AppliedDefaultItemStackLimit;
	bWroteSettings = true;
	UE_LOG(LogEasyDDConfig, Log, TEXT("Using host values: upload x%.2f (base %.4f s/item), stacks x%.2f (base %d)"),
		AppliedUploadMultiplier, AppliedDefaultTimeToUpload, AppliedStackMultiplier, AppliedDefaultItemStackLimit);
}

bool AEasyDDConfigSubsystem::ReadAllowAdminMenuChanges(const UWorld* World)
{
	if (const UConfigPropertyBool* Allow = FindBoolProperty(GetConfigRootSection(World), EasyDD::KeyAllowAdminMenuChanges))
	{
		return Allow->Value;
	}
	return true;
}

bool AEasyDDConfigSubsystem::ReadAllowAutoUpload(const UWorld* World)
{
	const UConfigPropertyBool* Allow = FindBoolProperty(GetConfigRootSection(World), EasyDD::KeyAllowAutoUpload);
	return !Allow || Allow->Value;
}

bool AEasyDDConfigSubsystem::ReadAutoUploadExistingItems(const UWorld* World)
{
	const UConfigPropertyBool* Existing = FindBoolProperty(GetConfigRootSection(World), EasyDD::KeyAutoUploadExistingItems);
	return !Existing || Existing->Value;
}

void AEasyDDConfigSubsystem::OnLocalPreferenceCheck()
{
	AFGPlayerController* PlayerController = GetWorld() ? Cast<AFGPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	if (!PlayerController || !PlayerController->PlayerState)
	{
		return;
	}
	const int32 Now = ReadAutoUploadExistingItems(GetWorld()) ? 1 : 0;
	if (Now == SentExistingItems)
	{
		return;
	}
	if (UEasyDDConfigRCO* RCO = Cast<UEasyDDConfigRCO>(PlayerController->GetRemoteCallObjectOfClass(UEasyDDConfigRCO::StaticClass())))
	{
		RCO->Server_SetAutoUploadExistingItems(Now != 0);
		SentExistingItems = Now;
	}
}

void AEasyDDConfigSubsystem::UpdateReplicatedConfig()
{
	EasyDD::AdminSync::FValues Values;
	if (!EasyDD::AdminSync::Read(GetConfigRootSection(GetWorld()), Values))
	{
		return;
	}
	ServerConfigUpload = Values.Upload;
	ServerConfigStack = Values.Stack;
	bServerConfigBatching = Values.bBatching;
	bServerConfigExtreme = Values.bExtreme;
	ServerConfigExtraSlots = Values.ExtraSlots;
	bServerAllowsAutoUpload = Values.bAutoUpload;
	bServerAllowsAdminMenu = GetWorld() && GetWorld()->GetNetMode() == NM_DedicatedServer && ReadAllowAdminMenuChanges(GetWorld());
	bServerConfigValid = true;
	ForceNetUpdate();
}

namespace
{
	void ShowLocalChat(UWorld* World, const FString& Text)
	{
		UE_LOG(LogEasyDDConfig, Log, TEXT("%s"), *Text);
		if (AFGChatManager* Chat = World && EasyDD::Layout::ChatMessageMatches() ? AFGChatManager::Get(World) : nullptr)
		{
			FChatMessageStruct Line;
			Line.MessageType = EFGChatMessageType::CMT_SystemMessage;
			Line.MessageSender = FText::FromString(TEXT("Easy DD Config"));
			Line.MessageText = FText::FromString(Text);
			Chat->AddChatMessageToReceived(Line);
		}
	}
}

EasyDD::AdminSync::FValues AEasyDDConfigSubsystem::GetReplicatedServerValues() const
{
	EasyDD::AdminSync::FValues Values;
	Values.Upload = ServerConfigUpload;
	Values.Stack = ServerConfigStack;
	Values.bBatching = bServerConfigBatching;
	Values.bExtreme = bServerConfigExtreme;
	Values.ExtraSlots = ServerConfigExtraSlots;
	Values.bAutoUpload = bServerAllowsAutoUpload;
	return Values;
}

bool AEasyDDConfigSubsystem::IsLocalPlayerServerAdmin() const
{
	UWorld* World = GetWorld();
	if (!World || World->GetNetMode() != NM_Client)
	{
		return false;
	}
	const AFGPlayerController* PlayerController = Cast<AFGPlayerController>(World->GetFirstPlayerController());
	return PlayerController && PlayerController->GetDSPrivilegeLevel() == EPrivilegeLevel::Administrator;
}

void AEasyDDConfigSubsystem::OnRep_ServerConfig()
{
	if (bMirroring)
	{
		ApplyMirror(); // another admin or the server console changed something, or the server answered our change
	}
	else
	{
		OnAdminCheck();
	}
}

void AEasyDDConfigSubsystem::OnAdminCheck()
{
	const bool bWant = bServerConfigValid && bServerAllowsAdminMenu && IsLocalPlayerServerAdmin();
	if (bWant && !bMirroring)
	{
		StartMirroring();
	}
	else if (!bWant && bMirroring)
	{
		StopMirroring(TEXT("no longer a server admin here, or the server turned admin menu changes off"));
	}
}

void AEasyDDConfigSubsystem::StartMirroring()
{
	UConfigPropertySection* Root = GetConfigRootSection(GetWorld());
	if (!Root)
	{
		return;
	}
	// Keep an existing backup: it holds the player's own values from before (the restore at game start removes stale ones).
	if (!EasyDD::AdminSync::HasBackup())
	{
		EasyDD::AdminSync::FValues Own;
		if (!EasyDD::AdminSync::Read(Root, Own) || !EasyDD::AdminSync::SaveBackup(Own))
		{
			return;
		}
	}
	bMirroring = true;
	Root->OnPropertyValueChanged.AddUniqueDynamic(this, &AEasyDDConfigSubsystem::OnClientMenuChanged);
	ClientBoundSection = Root;
	ApplyMirror();
	ShowLocalChat(GetWorld(), TEXT("You are a server admin: the Easy DD Config Mods menu now shows this server's settings, and changes you make there go to the server. Your own settings come back when you leave."));
}

void AEasyDDConfigSubsystem::StopMirroring(const TCHAR* Why)
{
	bMirroring = false;
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(ClientMenuDebounceTimer);
	}
	UConfigPropertySection* Root = ClientBoundSection.Get();
	if (Root)
	{
		Root->OnPropertyValueChanged.RemoveDynamic(this, &AEasyDDConfigSubsystem::OnClientMenuChanged);
	}
	ClientBoundSection.Reset();
	const UGameInstance* GameInstance = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
	UConfigManager* ConfigManager = GameInstance ? GameInstance->GetSubsystem<UConfigManager>() : nullptr;
	if (!Root)
	{
		Root = GetConfigRootSection(GetWorld());
	}
	EasyDD::AdminSync::RestoreBackup(ConfigManager, Root, Why);
}

void AEasyDDConfigSubsystem::ApplyMirror()
{
	UConfigPropertySection* Root = ClientBoundSection.Get();
	if (!Root)
	{
		return;
	}
	MirroredServerValues = GetReplicatedServerValues();
	TGuardValue<bool> Guard(bApplyingMirror, true);
	if (EasyDD::AdminSync::Write(Root, MirroredServerValues))
	{
		Root->MarkDirty(); // saves this machine's cfg (the backup holds the player's own values) and updates open tooltips
	}
}

void AEasyDDConfigSubsystem::OnAdminRequestRefused()
{
	if (bMirroring)
	{
		ApplyMirror();
	}
}

void AEasyDDConfigSubsystem::OnClientMenuChanged()
{
	if (bApplyingMirror || !bMirroring)
	{
		return;
	}
	// Sliders and spinboxes fire once per step; send once the player stops.
	GetWorldTimerManager().SetTimer(ClientMenuDebounceTimer, this, &AEasyDDConfigSubsystem::SendMenuChanges, 0.5f, false);
}

void AEasyDDConfigSubsystem::SendMenuChanges()
{
	UConfigPropertySection* Root = ClientBoundSection.Get();
	EasyDD::AdminSync::FValues Now;
	if (!bMirroring || !Root || !EasyDD::AdminSync::Read(Root, Now))
	{
		return;
	}
	const TArray<TPair<FString, FString>> Changes = EasyDD::AdminSync::Diff(MirroredServerValues, Now);
	if (Changes.Num() == 0)
	{
		return;
	}
	AFGPlayerController* PlayerController = GetWorld() ? Cast<AFGPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	// The exported (non-template) lookup: the template version is inline and reads mRemoteCallObjects at a compiled offset.
	UEasyDDConfigRCO* RCO = PlayerController ? Cast<UEasyDDConfigRCO>(PlayerController->GetRemoteCallObjectOfClass(UEasyDDConfigRCO::StaticClass())) : nullptr;
	if (!RCO)
	{
		UE_LOG(LogEasyDDConfig, Warning, TEXT("Can't send menu changes to the server: no Easy DD Config channel on this player (does the server run the same version?)"));
		ApplyMirror();
		return;
	}
	// Only what changed is sent, so the admin's other values can't overwrite the server's.
	for (const TPair<FString, FString>& Change : Changes)
	{
		UE_LOG(LogEasyDDConfig, Log, TEXT("Sending to the server: %s = %s"), *Change.Key, *Change.Value);
		RCO->Server_SetConfigValue(Change.Key, Change.Value);
	}
}

bool AEasyDDConfigSubsystem::SetConfigValue(const UWorld* World, const FString& Key, const FString& ValueText, FString& OutMessage)
{
	// AutoUploadExistingItems is each player's own setting, so a client may change it.
	if (World && World->GetNetMode() == NM_Client && !Key.Equals(EasyDD::KeyAutoUploadExistingItems, ESearchCase::IgnoreCase))
	{
		OutMessage = TEXT("Refused: this is a client. Settings come from the host or server.");
		return false;
	}
	UConfigPropertySection* Root = GetConfigRootSection(World);

	if (IsBoolKey(Key))
	{
		bool bNewValue = false;
		if (!ParseSwitch(ValueText, bNewValue))
		{
			OutMessage = FString::Printf(TEXT("Refused: %s takes true or false."), *Key);
			return false;
		}
		FString CanonicalKey;
		UConfigPropertyBool* Property = FindBoolProperty(Root, Key, &CanonicalKey);
		if (!Property)
		{
			OutMessage = FString::Printf(TEXT("Configuration '%s' or key '%s' not found."), EasyDD::ModReference, *Key);
			return false;
		}
		Property->Value = bNewValue;
		Property->MarkDirty();
		OutMessage = FString::Printf(TEXT("%s set to %s. Applies within a second."), *CanonicalKey, bNewValue ? TEXT("true") : TEXT("false"));
		return true;
	}

	if (IsIntKey(Key))
	{
		const double Number = FCString::Atod(*ValueText);
		if (!ValueText.IsNumeric() || !FMath::IsFinite(Number) || FMath::Frac(Number) != 0.0 || FMath::Abs(Number) > 1.0e6)
		{
			OutMessage = FString::Printf(TEXT("Refused: %s takes a whole number."), *Key);
			return false;
		}
		FString CanonicalKey;
		UConfigPropertyInteger* Property = FindIntProperty(Root, Key, &CanonicalKey);
		if (!Property)
		{
			OutMessage = FString::Printf(TEXT("Configuration '%s' or key '%s' not found."), EasyDD::ModReference, *Key);
			return false;
		}
		const int32 NewValue = static_cast<int32>(Number);
		Property->Value = NewValue;
		Property->MarkDirty();
		const UConfigPropertyBool* ExtremeSwitch = FindBoolProperty(Root, EasyDD::KeyAllowExtremeMultipliers);
		const bool bExtreme = ExtremeSwitch && ExtremeSwitch->Value;
		const int32 Max = MaxExtraSlotsFor(bExtreme);
		const int32 Sanitized = FMath::Clamp(NewValue, 0, Max);
		const FString Note = Sanitized == NewValue ? FString()
			: FString::Printf(TEXT(" (will be clamped to %d%s)"), Sanitized, bExtreme || NewValue < 0 ? TEXT("") : TEXT("; set AllowExtremeMultipliers true to go up to 250"));
		OutMessage = FString::Printf(TEXT("%s set to %d%s. Applies within a second."), *CanonicalKey, NewValue, *Note);
		return true;
	}

	if (!IsFloatKey(Key))
	{
		OutMessage = FString::Printf(TEXT("Unknown key '%s'. Valid keys: %s, %s, %s, %s, %s, %s, %s, %s"), *Key,
			EasyDD::KeyUploadSpeedMultiplier, EasyDD::KeyStackLimitMultiplier, EasyDD::KeyExtraUploadSlots, EasyDD::KeyBatchDepotNetworkUpdates,
			EasyDD::KeyAllowExtremeMultipliers, EasyDD::KeyAllowAutoUpload, EasyDD::KeyAutoUploadExistingItems, EasyDD::KeyAllowAdminMenuChanges);
		return false;
	}
	const float NewValue = FCString::Atof(*ValueText);
	if (!ValueText.IsNumeric() || !FMath::IsFinite(NewValue))
	{
		OutMessage = TEXT("Refused: value must be a finite number.");
		return false;
	}
	FString CanonicalKey;
	UConfigPropertyFloat* Property = FindFloatProperty(Root, Key, &CanonicalKey);
	if (!Property)
	{
		OutMessage = FString::Printf(TEXT("Configuration '%s' or key '%s' not found."), EasyDD::ModReference, *Key);
		return false;
	}
	Property->Value = NewValue;
	// MarkDirty saves the file, refreshes SML's caches and fires OnPropertyValueChanged, which applies the value.
	Property->MarkDirty();

	const bool bUpload = CanonicalKey.Equals(EasyDD::KeyUploadSpeedMultiplier);
	const UConfigPropertyBool* ExtremeSwitch = FindBoolProperty(Root, EasyDD::KeyAllowExtremeMultipliers);
	const bool bExtreme = ExtremeSwitch && ExtremeSwitch->Value;
	const FMultiplierBounds Bounds = FMultiplierBounds::For(bExtreme);
	const float Sanitized = bUpload
		? SanitizeMultiplier(NewValue, Bounds.MinUpload, Bounds.MaxUpload)
		: SanitizeMultiplier(NewValue, Bounds.MinStack, Bounds.MaxStack);
	const bool bClamped = bUpload
		? IsOutsideRange(NewValue, Bounds.MinUpload, Bounds.MaxUpload)
		: IsOutsideRange(NewValue, Bounds.MinStack, Bounds.MaxStack);
	FString Note;
	if (bClamped)
	{
		Note = FString::Printf(TEXT(" (will be clamped to %g%s)"), Sanitized,
			bExtreme ? TEXT("") : TEXT("; set AllowExtremeMultipliers true to go higher"));
	}
	else if (Sanitized != NewValue)
	{
		Note = FString::Printf(TEXT(" (applied as %g, rounded to one decimal place)"), Sanitized);
	}
	OutMessage = FString::Printf(TEXT("%s set to %g%s. Applies within a second."), *CanonicalKey, NewValue, *Note);
	return true;
}

bool AEasyDDConfigSubsystem::ReloadConfigFromDisk(const UWorld* World, FString& OutMessage)
{
	if (World && World->GetNetMode() == NM_Client)
	{
		OutMessage = TEXT("Refused: this is a client. Settings come from the host or server.");
		return false;
	}
	UConfigPropertySection* Root = GetConfigRootSection(World);
	if (!Root)
	{
		OutMessage = FString::Printf(TEXT("Configuration '%s' is not registered."), EasyDD::ModReference);
		return false;
	}

	const FString FilePath = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(UConfigManager::GetConfigurationFolderPath(), FString(EasyDD::ModReference) + TEXT(".cfg")));
	FString Contents;
	if (!FFileHelper::LoadFileToString(Contents, *FilePath))
	{
		OutMessage = FString::Printf(TEXT("Could not read %s"), *FilePath);
		return false;
	}
	TSharedPtr<FJsonObject> Json;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Contents);
	if (!FJsonSerializer::Deserialize(Reader, Json) || !Json.IsValid())
	{
		OutMessage = FString::Printf(TEXT("%s is not valid JSON; nothing changed."), *FilePath);
		return false;
	}

	int32 Updated = 0;
	for (const TCHAR* Key : {EasyDD::KeyUploadSpeedMultiplier, EasyDD::KeyStackLimitMultiplier})
	{
		double Number = 0.0;
		UConfigPropertyFloat* Property = FindFloatProperty(Root, Key);
		if (Property && Json->TryGetNumberField(Key, Number) && FMath::IsFinite(Number))
		{
			Property->Value = static_cast<float>(Number);
			++Updated;
		}
	}
	{
		double Number = 0.0;
		UConfigPropertyInteger* Property = FindIntProperty(Root, EasyDD::KeyExtraUploadSlots);
		if (Property && Json->TryGetNumberField(EasyDD::KeyExtraUploadSlots, Number) && FMath::IsFinite(Number))
		{
			Property->Value = static_cast<int32>(FMath::Clamp(FMath::RoundToDouble(Number), -1.0e6, 1.0e6)); // clamped to 0-20/250 when applied
			++Updated;
		}
	}
	for (const TCHAR* Key : {EasyDD::KeyBatchDepotNetworkUpdates, EasyDD::KeyAllowExtremeMultipliers, EasyDD::KeyAllowAutoUpload,
		EasyDD::KeyAutoUploadExistingItems, EasyDD::KeyAllowAdminMenuChanges})
	{
		bool bSwitch = false;
		UConfigPropertyBool* Property = FindBoolProperty(Root, Key);
		if (Property && Json->TryGetBoolField(Key, bSwitch))
		{
			Property->Value = bSwitch;
			++Updated;
		}
	}
	if (Updated == 0)
	{
		OutMessage = FString::Printf(TEXT("No usable values found in %s; nothing changed."), *FilePath);
		return false;
	}
	// One MarkDirty on the root saves, refreshes caches and fires the change handler once.
	Root->MarkDirty();
	OutMessage = FString::Printf(TEXT("Reloaded %d value(s) from %s. Applies within a second."), Updated, *FilePath);
	return true;
}

void AEasyDDConfigSubsystem::DescribeStatus(FOutputDevice& Ar) const
{
	UWorld* World = GetWorld();
	const UFGCentralStorageSettings* Settings = GetSettings();
	TArray<FString> Lines;

	Lines.Add(FString::Printf(TEXT("Easy DD Config status (%s)"), NetModeName(World)));
	if (GVanilla.bCaptured)
	{
		Lines.Add(FString::Printf(TEXT("  Vanilla: %.4f s/item (%.2f items/min), max research decrease %.2f%%, %d stack(s) base%s"),
			GVanilla.Values.TimeToUpload, ItemsPerMinute(GVanilla.Values.TimeToUpload), GVanilla.Values.MaxTimeToUploadPercentageDecrease,
			GVanilla.Values.ItemStackLimit, GVanilla.Values.IsValid() ? TEXT("") : TEXT("  [INVALID - mod inactive]")));
	}
	else
	{
		Lines.Add(TEXT("  Vanilla: not captured yet (nothing applied)"));
	}

	if (HasAuthority())
	{
		float Upload = DefaultMultiplier;
		float Stack = DefaultMultiplier;
		ReadConfig(Upload, Stack);
		Lines.Add(FString::Printf(TEXT("  Config on this machine: %s=%.2f, %s=%.2f, %s=%d, %s=%s, %s=%s"), EasyDD::KeyUploadSpeedMultiplier, Upload, EasyDD::KeyStackLimitMultiplier, Stack,
			EasyDD::KeyExtraUploadSlots, ReadExtraUploadSlots(/*bLogWarnings=*/false),
			EasyDD::KeyBatchDepotNetworkUpdates, ReadBatchingSetting() ? TEXT("true") : TEXT("false"),
			EasyDD::KeyAllowExtremeMultipliers, ReadExtremeSetting() ? TEXT("true") : TEXT("false")));
		if (World && World->GetNetMode() == NM_DedicatedServer)
		{
			Lines.Add(FString::Printf(TEXT("  Admin menu changes (%s): %s"), EasyDD::KeyAllowAdminMenuChanges,
				ReadAllowAdminMenuChanges(World) ? TEXT("allowed; server admins can change these settings from their own Mods menu") : TEXT("off")));
		}
	}
	else
	{
		Lines.Add(bMirroring
			? TEXT("  Config on this machine: showing the server's values (you are a server admin; your own come back when you leave)")
			: TEXT("  Config on this machine: ignored (client); the host's values apply"));
	}
	Lines.Add(FString::Printf(TEXT("  In effect: upload x%.2f, stacks x%.2f, research stack bonus %d"), AppliedUploadMultiplier, AppliedStackMultiplier, AppliedResearchStackBonus));
	if (CoreLayoutMatches())
	{
		Lines.Add(FString::Printf(TEXT("  Settings now: mDefaultTimeToUpload=%.4f, mMaxTimeToUploadPercentageDecrease=%.2f, mDefaultItemStackLimit=%d"),
			Settings->mDefaultTimeToUpload, Settings->mMaxTimeToUploadPercentageDecrease, Settings->mDefaultItemStackLimit));
	}
	else
	{
		Lines.Add(TEXT("  Settings now: not read; this game version's depot settings differ from the version Easy DD Config was built for, so the mod is inactive (see the log; look for an update)"));
	}

	if (const AFGUnlockSubsystem* Unlock = AFGUnlockSubsystem::Get(World))
	{
		// Printed in double with 4 decimals so a rate a hair below the exact one (the "4,799.999" display) shows up here.
		const float Time = Unlock->GetCentralStorageTimeToUpload();
		Lines.Add(FString::Printf(TEXT("  Game (unlock subsystem): %.9f s/item (%.4f items/min), %d stack(s)%s"),
			Time, Time > 0.0f ? 60.0 / static_cast<double>(Time) : 0.0, Unlock->GetCentralStorageItemStackLimit(),
			World && World->GetNetMode() == NM_Client ? TEXT(" without research (a client isn't told the bonus)") : TEXT("")));
	}
	if (const AFGCentralStorageSubsystem* CentralStorage = AFGCentralStorageSubsystem::Get(World))
	{
		const float Time = CentralStorage->GetCentralStorageTimeToUpload();
		Lines.Add(FString::Printf(TEXT("  Game (central storage): %.9f s/item (%.4f items/min), %d stack(s) per item"),
			Time, Time > 0.0f ? 60.0 / static_cast<double>(Time) : 0.0, GetDepotStackLimit(World)));
	}
	int32 Containers = 0;
	if (World)
	{
		for (TActorIterator<AFGCentralStorageContainer> It(World); It; ++It)
		{
			++Containers;
		}
	}
	Lines.Add(FString::Printf(TEXT("  Uploaders in world: %d"), Containers));

	// Upload slots
	if (!UploadSlotsLayoutMatches())
	{
		Lines.Add(TEXT("  Upload slots: extra slots off; this game version's player settings or inventory layout differs from the version Easy DD Config was built for (see the log)"));
	}
	else
	{
		const AFGUnlockSubsystem* SlotUnlock = AFGUnlockSubsystem::Get(World);
		Lines.Add(FString::Printf(TEXT("  Upload slots: %s=%d in effect -> base %d (vanilla %d)%s; game total per player %d"),
			EasyDD::KeyExtraUploadSlots, AppliedExtraUploadSlots, GetMutableDefault<UFGPlayerSettings>()->mDefaultUploadSlots, GVanillaSlots.Base,
			HasAuthority() ? *FString::Printf(TEXT(", configured here %d"), ReadExtraUploadSlots(/*bLogWarnings=*/false)) : TEXT(""),
			SlotUnlock ? SlotUnlock->GetCentralStorageNumUploadSlots() : -1));
		if (HasAuthority() && World)
		{
			for (TActorIterator<AFGCharacterPlayer> It(World); It; ++It)
			{
				const int32 Size = EasyDD::Inventory::NumSlots(EasyDD::Inventory::PlayerUpload(*It));
				const int32* Pending = PendingShrinkLogged.Find(TWeakObjectPtr<AActor>(*It));
				Lines.Add(FString::Printf(TEXT("    %s: %d upload slot(s)%s"), *SlotOwnerLabel(*It), Size,
					Pending ? TEXT(" (shrinking: waiting for the extra slots to empty)") : TEXT("")));
			}
		}
	}
	if (HasAuthority())
	{
		if (const AEasyDDAutoUploadSubsystem* AutoUpload = AEasyDDAutoUploadSubsystem::Get(World))
		{
			AutoUpload->DescribeStatus(Lines);
		}
	}
	else
	{
		Lines.Add(FString::Printf(TEXT("  Auto-upload: %s by the host; this player's own \"%s\" is %s"), bServerAllowsAutoUpload ? TEXT("allowed") : TEXT("turned off"),
			EasyDD::KeyAutoUploadExistingItems, ReadAutoUploadExistingItems(World) ? TEXT("on") : TEXT("off")));
	}
	EasyDD::UploadBoost::DescribeStatus(Lines);
	EasyDD::NetBatch::DescribeStatus(World, Lines);

	for (const FString& Line : Lines)
	{
		Ar.Log(Line);
		UE_LOG(LogEasyDDConfig, Log, TEXT("%s"), *Line);
	}
}
