#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/SlateWrapperTypes.h"
#include "Containers/Ticker.h"
#include "EasyDDAutoUploadTypes.h"
#include "UI/FGUserWidget.h"

#include "EasyDDAutoUploadUI.generated.h"

class UBorder;
class UButton;
class UCheckBox;
class UEditableTextBox;
class UImage;
class UScrollBox;
class UTextBlock;
class UWrapBox;
class UEasyDDConfigRCO;
class UFGItemDescriptor;
struct FButtonStyle;

/**
 * Auto-upload controls in the depot panel (0.4.0 Phase 3). Both widgets are added to the panel's template by
 * EasyDD::UploadBar::InstallOnTemplate and build their own contents. They copy fonts and button styles from the panel's
 * "Take from inventory before Depot" row, so they look like the game's; plain engine styles if that row is missing.
 *
 * The bar sits just above the upload slots: a checkbox to turn auto-upload on or off, a one-line summary, and Edit...
 * The picker covers the depot panel while open: the mode, a search box, every item the depot accepts (click to pick),
 * Reset to defaults / Clear all, and Done. Changes are sent once, on Done, Esc / gamepad B (which close only the
 * picker) or when the panel closes, never lost. While open it takes the player's focus, the panel's own widgets under
 * it are hidden and the D-pad stops at its edges, so a gamepad cannot wander out (pad_sp chains 02v, 03c). Focused
 * controls get a ring in gamepad UI, since the game's button styles show no focus; item tiles never change colour on
 * focus or hover (orange means picked), and a line under the list names the focused or hovered item.
 *
 * Gamepad Y opens the picker from anywhere in the depot panel (Down in the long depot list never reaches the bar). It is
 * one of the panel's own keybindings, so the game's hint bar shows it; see UEasyDDAutoUploadBar::InstallPadKey.
 */
UCLASS(NotBlueprintable, Transient)
class UEasyDDAutoUploadBar : public UFGUserWidget
{
	GENERATED_BODY()

public:
	virtual bool Initialize() override;

	/** Redraws from the latest state (also called by the picker after Done). */
	void Refresh();
	/** Turns auto-upload on or off for this player (the checkbox). */
	void Toggle();
	/** Gives the player's focus to Edit... (the picker closing: a gamepad user lands where they opened it). */
	void FocusEdit();
	/** What the bar's summary says (tests). */
	FText GetSummary() const;

protected:
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;
	virtual void BeginDestroy() override;
	/** Shows the focus ring of the focused button (gamepad UI only). */
	virtual void NativeOnFocusChanging(const FWeakWidgetPath& PreviousFocusPath, const FWidgetPath& NewWidgetPath, const FFocusEvent& InFocusEvent) override;

private:
	UFUNCTION()
	void OnToggleClicked();
	UFUNCTION()
	void OnEditClicked();
	/** The panel's gamepad Y keybinding (called by name from UFGUserWidget's keybinding code). */
	UFUNCTION()
	FEventReply OnPadEditKey();

	/** Adds gamepad Y (open the picker) to the depot panel's keybindings, unless the panel binds Y itself. */
	void InstallPadKey();
	bool OnTick(float DeltaTime);
	/** Redraws the game's depot list when the stack limit has changed since the panel opened. */
	void RefreshDepotList();
	void StopTicking();
	UEasyDDConfigRCO* GetRco() const;
	bool IsAllowedByHost() const;
	void SetChecked(bool bChecked);
	void TryGameCheckLook();

	UPROPERTY(Transient)
	TObjectPtr<UButton> ToggleButton;
	/** Used only when the panel has no checkbox to copy the look from; otherwise collapsed. */
	UPROPERTY(Transient)
	TObjectPtr<UCheckBox> CheckBox;
	/** The game's look: a background that switches brushes, and the check mark on top while checked. */
	UPROPERTY(Transient)
	TObjectPtr<UImage> CheckBackground;
	UPROPERTY(Transient)
	TObjectPtr<UImage> CheckMark;
	/** UPROPERTY so the copied brushes keep their own textures referenced (not only through the panel's checkbox). */
	UPROPERTY(Transient)
	FSlateBrush UncheckedBrush;
	UPROPERTY(Transient)
	FSlateBrush CheckedBrush;
	bool bGameCheckLook = false;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> Label;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> SummaryText;
	UPROPERTY(Transient)
	TObjectPtr<UButton> EditButton;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> EditText;

	/** Each button and its focus ring (both live in this widget's tree). */
	TArray<TPair<TWeakObjectPtr<UWidget>, TWeakObjectPtr<UWidget>>> FocusRings;

	FTSTicker::FDelegateHandle TickHandle;
	FDelegateHandle StateHandle;
	TWeakObjectPtr<UEasyDDConfigRCO> BoundRco;
	bool bRequestedState = false;
	/** The stacks per item the depot list was drawn with; 0: not known yet. */
	int32 ShownStackLimit = 0;
};

/** One item in the picker: its icon, framed when picked. */
UCLASS(NotBlueprintable, Transient)
class UEasyDDAutoUploadTile : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual bool Initialize() override;
	void Setup(class UEasyDDAutoUploadPicker* InPicker, TSubclassOf<UFGItemDescriptor> InItem, const FText& InName, const FButtonStyle* Style);
	void SetState(bool bPicked, bool bLocked);
	/** The tile's button (what gamepad focus lands on) and the ring the picker shows while it has focus. */
	UButton* GetButton() const { return Button; }
	UWidget* GetFocusRing() const { return FocusRing; }
	const FText& GetItemName() const { return ItemName; }

	TSubclassOf<UFGItemDescriptor> Item;
	FString SearchName;

private:
	UFUNCTION()
	void OnClicked();
	UFUNCTION()
	void OnHovered();
	UFUNCTION()
	void OnUnhovered();

	UPROPERTY(Transient)
	TObjectPtr<UButton> Button;
	UPROPERTY(Transient)
	TObjectPtr<UBorder> Frame;
	UPROPERTY(Transient)
	TObjectPtr<UImage> Icon;
	UPROPERTY(Transient)
	TObjectPtr<UWidget> FocusRing;
	FText ItemName;
	TWeakObjectPtr<class UEasyDDAutoUploadPicker> Picker;
};

UCLASS(NotBlueprintable, Transient)
class UEasyDDAutoUploadPicker : public UFGUserWidget
{
	GENERATED_BODY()

public:
	virtual bool Initialize() override;

	/** Shows the picker with a copy of the player's current settings (does nothing until the server sent them). */
	void Open();
	bool IsOpen() const;
	/** The same steps the buttons take; also used by the test commands. */
	void SetMode(EEasyDDAutoUploadMode Mode);
	void TogglePick(TSubclassOf<UFGItemDescriptor> Item);
	void SetFilter(const FString& Text);
	void Done();
	/** Esc or the gamepad's back button while open: closes only the picker (keeping what was picked), not the panel. */
	void Back();
	/** Closes the picker (keeping what was picked) without taking focus: it is open but no longer on screen. */
	void Leave();
	/** Is it really shown, that is, in what its window lays out now (not in a folded-away panel)? */
	bool IsOnScreen() const;
	/** A D-pad press while open (from the input preprocessor, ahead of the depot panel's own D-pad bindings). */
	void PadNavigate(EUINavigation Direction, int32 UserIndex);
	/** How many items the list being edited holds (tests: did a gamepad A pick something). */
	int32 NumPicked() const { return Editing.List(EditedList()).Num(); }
	/** A tile reporting the mouse over it (nullptr: it left); the name line follows. */
	void SetHoveredTile(UEasyDDAutoUploadTile* Tile, bool bHovered);
	/** The tiles the search and mode leave visible, in grid order, and how many the first laid-out row holds. */
	TArray<const UEasyDDAutoUploadTile*> ShownTiles(int32& OutColumns) const;
	const UEasyDDAutoUploadTile* GetFocusedTile() const { return FocusedTile.Get(); }
	/** What the name line shows (tests). */
	FText GetNameLine() const;

protected:
	virtual void NativeDestruct() override;
	virtual void BeginDestroy() override;
	/** Shows the focus ring of the focused tile or button (gamepad UI only). */
	virtual void NativeOnFocusChanging(const FWeakWidgetPath& PreviousFocusPath, const FWidgetPath& NewWidgetPath, const FFocusEvent& InFocusEvent) override;
	/** Spike builds log pad keys reaching the picker here (dev.23 probes); otherwise the default behaviour. */
	virtual FReply NativeOnPreviewKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FReply NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;
	/** The right stick scrolls the list. */
	virtual FReply NativeOnAnalogValueChanged(const FGeometry& InGeometry, const FAnalogInputEvent& InAnalogEvent) override;
	virtual void OnInputDeviceTypeChanged_Implementation(EInputDeviceType DeviceType) override;
	/** Left stick moves inside the picker, done explicitly (see NavigationTarget; the D-pad comes through PadNavigate). */
	virtual FNavigationReply NativeOnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent, const FNavigationReply& InDefaultReply) override;

private:
	/** Where a D-pad press in Direction goes from the focused control: tiles by row and column, then the mode buttons
	 * above and the footer below. nullptr: stay (the picker's Stop rule). */
	UWidget* NavigationTarget(EUINavigation Direction, int32 UserIndex) const;

	UFUNCTION()
	void OnOnlyClicked();
	UFUNCTION()
	void OnExceptClicked();
	UFUNCTION()
	void OnResetClicked();
	UFUNCTION()
	void OnClearClicked();
	UFUNCTION()
	void OnDoneClicked();
	UFUNCTION()
	void OnSearchChanged(const FText& Text);

	void ApplyStyles();
	void BuildTiles();
	void UpdateView();
	/** bFocusEdit: hand the player's focus back to the bar's Edit... (not when the panel itself is going away). */
	void Close(bool bSend, bool bFocusEdit);
	EEasyDDAutoUploadList EditedList() const;
	UEasyDDConfigRCO* GetRco() const;
	/** While open, the panel's own widgets under the picker are hidden, so gamepad focus cannot wander onto them. */
	void SetCoveredHidden(bool bHidden);
	/** Gamepad UI: focus on the first item that can be picked (or the mode button); mouse and keyboard: the search box. */
	void FocusFirst();
	void StopBackKeys();
	/** The hint bar's "A Select" and "B Done" while open, in place of the panel's own hints. */
	void InstallPadHints();
	/** The line under the list: the hovered item's name, else (gamepad UI) the focused one's, and whether it is picked. */
	void UpdateNameLine();

	/** Catches Esc / the gamepad back key before the game's own Close sees them (see EasyDDAutoUploadUI.cpp). */
	TSharedPtr<class FEasyDDPickerBackKeys> BackKeys;
	/** dev.23 input probe, spike builds only (FEasyDDKeyTrace). */
	TSharedPtr<class IInputProcessor> KeyTrace;
	/** The panel widgets this picker hid while open, with their visibility before (restored on close). */
	TArray<TPair<TWeakObjectPtr<UWidget>, ESlateVisibility>> Covered;
	/** Each tile's or button's focus ring (all live in this widget's tree). */
	TArray<TPair<TWeakObjectPtr<UWidget>, TWeakObjectPtr<UWidget>>> FocusRings;
	TWeakObjectPtr<UEasyDDAutoUploadTile> HoveredTile;
	TWeakObjectPtr<UEasyDDAutoUploadTile> FocusedTile;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> TitleText;
	UPROPERTY(Transient)
	TObjectPtr<UButton> OnlyButton;
	UPROPERTY(Transient)
	TObjectPtr<UButton> ExceptButton;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> OnlyText;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> ExceptText;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> ExplainText;
	UPROPERTY(Transient)
	TObjectPtr<UEditableTextBox> SearchBox;
	UPROPERTY(Transient)
	TObjectPtr<UScrollBox> GridScroll;
	UPROPERTY(Transient)
	TObjectPtr<UWrapBox> Grid;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> NameText;
	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> CountText;
	UPROPERTY(Transient)
	TObjectPtr<UButton> ResetButton;
	UPROPERTY(Transient)
	TObjectPtr<UButton> ClearButton;
	UPROPERTY(Transient)
	TObjectPtr<UButton> DoneButton;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextBlock>> FooterTexts;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UEasyDDAutoUploadTile>> Tiles;
	/** The items that have a tile (item classes are never unloaded while the game runs). */
	TSet<const UClass*> TileItems;

	FEasyDDAutoUploadSettings Editing;
	FString Filter;
	bool bOpen = false;
	bool bStyled = false;
};
