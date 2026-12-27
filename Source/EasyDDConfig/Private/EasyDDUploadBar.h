#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Containers/Ticker.h"
#include "Layout/Margin.h"

#include "EasyDDUploadBar.generated.h"

class FObjectPropertyBase;
class UCanvasPanelSlot;

/**
 * The upload slots of the depot panel (BPW_CentralStorage_Inventory) with more slots than fit on one line.
 *
 * The game draws them on one 328 px line, so with extra slots each slot gets squeezed (45 slots -> 5 px each). Measured in
 * the 0.4.0 layout runs: wrapping (the grid's mUseLinearSize = false) gives rows of 6 full-size slots, but the bar has to
 * get taller and scroll, and the depot list above it has to make room.
 *
 * InstallOnTemplate() edits the panel's widget template once (client only): the grid goes into a SizeBox + ScrollBox
 * that keep its canvas slot, wraps instead of squeezing, and a small sizing widget is added next to it. Every panel built
 * afterwards starts that way, so nothing is moved at runtime (moving the live grid empties it). The sizing widget then
 * sizes the area from the slot count each time the panel is open.
 */
namespace EasyDD::UploadBar
{
	/** Once per process; does nothing on a dedicated server, or if the panel's layout is not the one measured (logged once). */
	void InstallOnTemplate();
}

/** Added to the depot panel's template next to the upload grid; sizes the upload area while the panel is open. */
UCLASS(NotBlueprintable, Transient)
class UEasyDDUploadBarSizer : public UUserWidget
{
	GENERATED_BODY()

protected:
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;
	virtual void BeginDestroy() override;

private:
	bool OnTick(float DeltaTime);
	void Update();
	void StopTicking();

	FTSTicker::FDelegateHandle TickHandle;

	/** Found once per panel in NativeConstruct (each open panel is a fresh copy of the template, with a fresh sizer). */
	TWeakObjectPtr<UWidget> Box;
	TWeakObjectPtr<UUserWidget> Grid;
	TWeakObjectPtr<class UCanvasPanelSlot> ListSlot;
	TWeakObjectPtr<class UCanvasPanelSlot> BackgroundSlot;
	TWeakObjectPtr<class UCanvasPanelSlot> DragSlot;
	TWeakObjectPtr<class UCanvasPanelSlot> BoxSlot;
	TWeakObjectPtr<class UCanvasPanelSlot> AutoBarSlot;
	const FObjectPropertyBase* InventoryProperty = nullptr;

	/** The panel's own values, read once per panel (each open panel is a fresh copy of the template). */
	bool bHaveVanilla = false;
	float VanillaListBottom = 0.f;
	float VanillaBackground = 0.f;
	float VanillaDragFeedback = 0.f;
	FMargin VanillaBoxOffsets;

	/** What was applied last, so the layout is only written when something changed. */
	float AppliedGrow = -1.f;
	int32 AppliedBoxHeight = -1;

	/** Columns as the grid reports them, read again only when the slot count changes. */
	int32 KnownSlots = -1;
	int32 KnownColumns = 1;
};
