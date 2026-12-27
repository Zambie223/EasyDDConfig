#pragma once

#include "CoreMinimal.h"
#include "Templates/SubclassOf.h"

class UFGItemDescriptor;
class UFGRecipe;
class UFGSchematic;
class UWorld;
struct FInventoryStack;

/** Item classifications for auto-upload. */
namespace EasyDD::Items
{
	/** A real, pickable item class: not abstract or a Blueprint skeleton, and it has a name (creature projectiles don't). */
	bool IsListableItem(const UClass* Class);

	/** Healing and food, equipment, or ammo and explosives: the item kinds protected by default. */
	bool IsProtectedKind(const UClass* Class);

	/** Appends the recipes a schematic unlocks (its UFGUnlockRecipe entries, read by reflection). False if the game's
	 *  unlock type has no recipe list this version knows (logged once). */
	bool AppendSchematicRecipes(TSubclassOf<UFGSchematic> Schematic, TArray<TSubclassOf<UFGRecipe>>& Out);

	struct FProtectedDefaults
	{
		/** The defaults, sorted by class name. */
		TArray<TSubclassOf<UFGItemDescriptor>> Items;
		/** Every item any recipe in the game makes or uses: what the defaults were chosen from. */
		TSet<const UClass*> Known;
		/** False if the game had no recipes to read yet (try again later; don't keep this result). */
		bool bComplete = false;
	};

	/**
	 * The "Never auto-upload" defaults: equipment, ammo and explosives, healing and food, and the items equipment uses
	 * (jetpack fuels, chainsaw fuel, gas mask and hazmat filters...), the way Reload From DD finds them, so modded
	 * equipment and ammo are included. Chosen from the items of every recipe in the game (the recipe manager's full list
	 * and every schematic's recipe unlocks), not from whatever classes happen to be loaded: that made a dedicated server
	 * build 62 defaults where single player built 77, and unused equipment in the game files added Cable and Iron Screws
	 * (0.4.0-dev.16). The same on every machine with the same game and mods.
	 */
	FProtectedDefaults BuildProtectedDefaults(UWorld* World);

	/**
	 * Never moved in "everything except" mode, even if the player removed it from the Never list: spare equipment
	 * (not consumables) and any stack carrying item state (equipment holding loaded ammo, for example). Only picking the
	 * item by name in "only listed" mode moves it.
	 */
	bool IsAlwaysProtected(const FInventoryStack& Stack);
}
