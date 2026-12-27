#pragma once

#include "CoreMinimal.h"

class AFGCharacterPlayer;
class UFGInventoryComponent;
struct FInventoryStack;

/**
 * Inventory reads that don't compile game field positions into the mod.
 *
 * UFGInventoryComponent's inline helpers (GetSizeLinear, IsIndexEmpty, IsValidIndex) read the private mInventoryStacks
 * at an offset fixed at compile time, and AFGCharacterPlayer's inline GetInventory/GetUploadInventory do the same for
 * the player's inventories. A game patch can move those fields (see EasyDDLayoutGuard.h), so these helpers go through
 * reflection, which always has the running game's layout. FInventoryStack is still copied by value into exported game
 * functions, so its layout is checked once (TypesMatch) before any of this is used.
 */
namespace EasyDD::Inventory
{
	/** FInventoryStack and FInventoryItem have the layout the mod was built with. Checked once per process (logs once if not). */
	bool TypesMatch();

	/** Number of slots, or INDEX_NONE if the inventory is null or its slot array can't be found. */
	int32 NumSlots(const UFGInventoryComponent* Inventory);

	/** True if the slot holds at least one item (copied into OutStack). Exported game call plus a struct read. */
	bool GetStack(const UFGInventoryComponent* Inventory, int32 Index, FInventoryStack& OutStack);

	/** The player's main inventory and upload-to-depot inventory (AFGCharacterPlayer::mInventory / mUploadInventory). */
	UFGInventoryComponent* PlayerMain(const AFGCharacterPlayer* Player);
	UFGInventoryComponent* PlayerUpload(const AFGCharacterPlayer* Player);
}
