#pragma once

// 0.4.0 spike helpers (development builds only: the console commands that use these are compiled only when
// EASYDD_DEV_SPIKE=1 in EasyDDConfig.Build.cs). They answer the plan's questions S1-S7 in the running game:
// upload slot counts and resizing, where added items come from, server-side moves, which items the depot accepts,
// and the live widget tree of the inventory's upload panel. Remove or replace before release.

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "UObject/Object.h"
#include "EasyDDDevSpike.generated.h"

class UFGInventoryComponent;
class UFGItemDescriptor;

/** Logs one inventory's item added / removed events, naming where each item came from or went. */
UCLASS(Transient)
class UEasyDDSpikeListener : public UObject
{
	GENERATED_BODY()

public:
	FString PlayerName;
	FString InventoryLabel;
	TWeakObjectPtr<UFGInventoryComponent> Watched;
	TWeakObjectPtr<UFGInventoryComponent> PlayerMain;
	TWeakObjectPtr<UFGInventoryComponent> PlayerUpload;

	UFUNCTION()
	void OnAdded(TSubclassOf<UFGItemDescriptor> ItemClass, int32 NumAdded, UFGInventoryComponent* SourceInventory);

	UFUNCTION()
	void OnRemoved(TSubclassOf<UFGItemDescriptor> ItemClass, int32 NumRemoved, UFGInventoryComponent* TargetInventory);

	FString Describe(const UFGInventoryComponent* Other) const;
};

/**
 * A small native window (no Blueprint asset) to test focus and Escape on top of the inventory screen: it should take
 * keyboard focus, accept typing in its text box, and close on Escape without the inventory closing too.
 */
UCLASS()
class UEasyDDSpikeModal : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual bool Initialize() override;

protected:
	virtual FReply NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FReply NativeOnPreviewKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;
};

/** A test button injected into the upload panel; clicking it opens UEasyDDSpikeModal. */
UCLASS()
class UEasyDDSpikeButton : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual bool Initialize() override;

private:
	UFUNCTION()
	void OnClicked();
};
