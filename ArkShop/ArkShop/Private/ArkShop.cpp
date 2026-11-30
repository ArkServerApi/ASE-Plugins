#include "Database/MysqlDB.h"
#include "Database/SqlLiteDB.h"

#include "ArkShop.h"

#include <fstream>
#include <algorithm>
#include <limits>

#include <ArkPermissions.h>
#include <DBHelper.h>
#include <Kits.h>
#include <Points.h>
#include <Store.h>

#include "StoreSell.h"
#include "TimedRewards.h"
#include <ArkShopUIHelper.h>

#pragma comment(lib, "ArkApi.lib")
#pragma comment(lib, "Permissions.lib")

DECLARE_HOOK(AShooterGameMode_HandleNewPlayer, bool, AShooterGameMode*, AShooterPlayerController*, UPrimalPlayerData*, AShooterCharacter*, bool);
DECLARE_HOOK(AShooterGameMode_Logout, void, AShooterGameMode*, AController*);
DECLARE_HOOK(URCONServer_Init, bool, URCONServer*, FString, int, UShooterCheatManager*);
DECLARE_HOOK(AShooterPlayerController_GridTravelToLocalPos, void, AShooterPlayerController*, unsigned __int16, unsigned __int16, FVector*);

FString closed_store_reason;
bool store_enabled = true;

FString ArkShop::SetMapName()
{
	if (!ArkShop::MapName.IsEmpty())
		return ArkShop::MapName;

	LPWSTR* argv;
	int argc;
	int i;
	FString param(L"-serverkey=");
	FString LocalMapName;

	ArkApi::GetApiUtils().GetShooterGameMode()->GetMapName(&LocalMapName);

	argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (NULL != argv)
	{
		for (i = 0; i < argc; i++)
		{
			FString arg(argv[i]);
			if (arg.Contains(param))
			{
				if (arg.RemoveFromStart(param))
				{
					LocalMapName = arg;
					break;
				}
			}
		}

		LocalFree(argv);
	}

	Log::GetLog()->info("MapName: {}", LocalMapName.ToString());
	ArkShop::MapName = LocalMapName;

	return ArkShop::MapName;
}

void ArkShop::PostToDiscord(const std::wstring log)
{
	if (!ArkShop::discord_enabled || ArkShop::discord_webhook_url.IsEmpty())
		return;

	// Built with the JSON library: a quote, backslash or newline in a player name, item ID or sender name
	// used to make the payload invalid, and the post was lost
	std::string payload;
	try
	{
		nlohmann::json body;
		body["content"] = "```stylus\n" + ArkApi::Tools::Utf8Encode(log) + "```";
		body["username"] = ArkShop::discord_sender_name;
		body["avatar_url"] = nullptr;
		payload = body.dump();
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("({} {}) Couldn't build the Discord message: {}", __FILE__, __FUNCTION__, exception.what());
		return;
	}

	UWorld* world = ArkApi::GetApiUtils().GetWorld();
	auto* game_state = world != nullptr ? static_cast<AShooterGameState*>(world->GameStateField()) : nullptr;
	if (game_state == nullptr)
		return;

	FString output(ArkApi::Tools::Utf8Decode(payload).c_str());
	game_state->HTTPPostRequest(ArkShop::discord_webhook_url, output);
}

float ArkShop::getStatValue(float StatModifier, float InitialValueConstant, float RandomizerRangeMultiplier, float StateModifierScale, bool bDisplayAsPercent)
{
	float ItemStatValue;

	if (bDisplayAsPercent)
		InitialValueConstant += 100;

	if (InitialValueConstant > StatModifier)
		StatModifier = InitialValueConstant;

	ItemStatValue = (StatModifier - InitialValueConstant) / (InitialValueConstant * RandomizerRangeMultiplier * StateModifierScale);

	return ItemStatValue;
}

void ArkShop::ApplyItemStats(TArray<UPrimalItem*> items, int armor, int durability, int damage)
{
	if (armor > 0 || durability > 0 || damage > 0)
	{
		// The game's FItemStatInfo may be larger than the header's 0x24; GetItemStatInfo writes the whole struct
		static const int stat_info_size = (std::max)(static_cast<int>(GetStructSize<FItemStatInfo>()), 0x24);

		for (UPrimalItem* item : items)
		{
			if (item == nullptr)
				continue;

			bool updated = false;

			if (armor > 0)
			{
				FItemStatInfo* itemstat = static_cast<FItemStatInfo*>(FMemory::Malloc(stat_info_size));
				RtlSecureZeroMemory(itemstat, stat_info_size);
				item->GetItemStatInfo(itemstat, EPrimalItemStat::Armor);

				if (itemstat->bUsed()())
				{
					float newStat = 0.f;
					bool percent = itemstat->bDisplayAsPercent()();

					newStat = getStatValue(static_cast<float>(armor), itemstat->InitialValueConstantField(), itemstat->RandomizerRangeMultiplierField(), itemstat->StateModifierScaleField(), percent);

					if (newStat >= 65536.f)
						newStat = 65535;

					item->ItemStatValuesField()()[EPrimalItemStat::Armor] = static_cast<unsigned short>(newStat);
					updated = true;
				}

				FMemory::Free(itemstat);
			}

			if (durability > 0)
			{
				FItemStatInfo* itemstat = static_cast<FItemStatInfo*>(FMemory::Malloc(stat_info_size));
				RtlSecureZeroMemory(itemstat, stat_info_size);
				item->GetItemStatInfo(itemstat, EPrimalItemStat::MaxDurability);

				if (itemstat->bUsed()())
				{
					float newStat = 0.f;
					bool percent = itemstat->bDisplayAsPercent()();

					newStat = getStatValue(static_cast<float>(durability), itemstat->InitialValueConstantField(), itemstat->RandomizerRangeMultiplierField(), itemstat->StateModifierScaleField(), percent) + 1;

					if (newStat >= 65536.f)
						newStat = 65535;

					item->ItemStatValuesField()()[EPrimalItemStat::MaxDurability] = static_cast<unsigned short>(newStat);
					item->ItemDurabilityField() = item->GetItemStatModifier(EPrimalItemStat::MaxDurability);
					updated = true;
				}

				FMemory::Free(itemstat);
			}

			if (damage > 0)
			{
				FItemStatInfo* itemstat = static_cast<FItemStatInfo*>(FMemory::Malloc(stat_info_size));
				RtlSecureZeroMemory(itemstat, stat_info_size);
				item->GetItemStatInfo(itemstat, EPrimalItemStat::WeaponDamagePercent);

				if (itemstat->bUsed()())
				{
					float newStat = 0.f;
					bool percent = itemstat->bDisplayAsPercent()();

					newStat = getStatValue(static_cast<float>(damage), itemstat->InitialValueConstantField(), itemstat->RandomizerRangeMultiplierField(), itemstat->StateModifierScaleField(), percent);

					if (newStat >= 65536.f)
						newStat = 65535;

					item->SetItemStatValues(EPrimalItemStat::WeaponDamagePercent, static_cast<int>(newStat));
					updated = true;
				}

				FMemory::Free(itemstat);
			}

			if (updated)
				item->UpdatedItem(false);
		}
	}
}

FString ArkShop::GetBlueprintShort(UObjectBase* object)
{
	if (object != nullptr && object->ClassField() != nullptr)
	{
		FString path_name;
		object->ClassField()->GetDefaultObject(true)->GetFullName(&path_name, nullptr);

		if (int find_index = 0; path_name.FindChar(' ', find_index))
		{
			path_name = path_name.Mid(find_index + 1,
				path_name.Len() - (find_index + (path_name.EndsWith(
					"_C", ESearchCase::
					CaseSensitive)
					? 3
					: 1)));
			path_name = path_name.Replace(L"Default__", L"", ESearchCase::CaseSensitive);
			return path_name;
		}
	}

	return FString("");
}

//Builds custom data for cryopod
FCustomItemData ArkShop::GetDinoCustomItemData(APrimalDinoCharacter* dino, UPrimalItem* saddle, bool Modded)
{
	FCustomItemData customItemData;

	if (!Modded)
	{
		FARKDinoData dinoData;
		dino->GetDinoData(&dinoData);

		//
		// Custom Data Name
		//
		customItemData.CustomDataName = FName("Dino", EFindName::FNAME_Add);

		// one time use settings
		customItemData.CustomDataNames.Add(FName("MissionTemporary", EFindName::FNAME_Add));
		customItemData.CustomDataNames.Add(FName("None", EFindName::FNAME_Find));

		//
		// Custom Data Floats
		//
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::Health]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::Stamina]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::Torpidity]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::Oxygen]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::Food]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::Water]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::Temperature]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::Weight]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::MeleeDamageMultiplier]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::SpeedMultiplier]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::TemperatureFortitude]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->CurrentStatusValuesField()()[EPrimalCharacterStatusValue::CraftingSpeedMultiplier]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::Health]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::Stamina]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::Torpidity]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::Oxygen]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::Food]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::Water]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::Temperature]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::Weight]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::MeleeDamageMultiplier]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::SpeedMultiplier]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::TemperatureFortitude]);
		customItemData.CustomDataFloats.Add(dino->MyCharacterStatusComponentField()->MaxStatusValuesField()()[EPrimalCharacterStatusValue::CraftingSpeedMultiplier]);
		customItemData.CustomDataFloats.Add(dino->bIsFemale()());

		//
		// Custom Data Doubles
		//
		auto t1 = ArkApi::GetApiUtils().GetShooterGameMode()->GetWorld()->TimeSecondsField();
		customItemData.CustomDataDoubles.Doubles.Add(t1);
		customItemData.CustomDataDoubles.Doubles.Add(dino->BabyNextCuddleTimeField() - t1);
		customItemData.CustomDataDoubles.Doubles.Add(dino->NextAllowedMatingTimeField());

		const float d1 = static_cast<float>(dino->RandomMutationsMaleField());
		const double d2 = static_cast<double>(d1);
		customItemData.CustomDataDoubles.Doubles.Add(d2);

		const float d3 = static_cast<float>(dino->RandomMutationsFemaleField());
		const double d4 = static_cast<double>(d3);
		customItemData.CustomDataDoubles.Doubles.Add(d4);

		auto stat = dino->MyCharacterStatusComponentField();
		if (stat)
		{
			const double d5 = static_cast<double>(stat->DinoImprintingQualityField());
			customItemData.CustomDataDoubles.Doubles.Add(d5);
		}

		//
		// Custom Data Strings
		//
		FString sNeutered{ "" };
		FString sGender{ "Male" };

		if (dino->bIsFemale()())
			sGender = "FEMALE";

		if (dino->bNeutered()())
			sNeutered = "NEUTERED";

		FString color_indices{};
		dino->GetColorSetInidcesAsString(&color_indices);
		customItemData.CustomDataStrings.Add(dinoData.DinoNameInMap);
		customItemData.CustomDataStrings.Add(dinoData.DinoName);
		customItemData.CustomDataStrings.Add(color_indices);
		customItemData.CustomDataStrings.Add(sNeutered);
		customItemData.CustomDataStrings.Add(sGender);

		//
		// Custom Data Classes
		//
		customItemData.CustomDataClasses.Add(dinoData.DinoClass);

		//
		// Custom Data Bytes
		//
		FCustomItemByteArray dinoBytes, saddlebytes;
		dinoBytes.Bytes = dinoData.DinoData;
		customItemData.CustomDataBytes.ByteArrays.Add(dinoBytes);

		if (saddle)
		{
			saddle->GetItemBytes(&saddlebytes.Bytes);
			customItemData.CustomDataBytes.ByteArrays.Add(saddlebytes);
		}
	}
	else
	{
		FARKDinoData dinoData;
		dino->GetDinoData(&dinoData);

		customItemData.CustomDataName = FName("Dino", EFindName::FNAME_Add);

		customItemData.CustomDataFloats.Add(1800.0f);
		customItemData.CustomDataFloats.Add(1.0f);

		customItemData.CustomDataStrings.Add(dinoData.DinoNameInMap); //0
		customItemData.CustomDataStrings.Add(dinoData.DinoName); //1
		customItemData.CustomDataStrings.Add(L"0"); //2
		customItemData.CustomDataStrings.Add(FString(std::to_string(dino->bNeutered()()))); //3
		customItemData.CustomDataStrings.Add(FString(std::to_string(dino->bIsFemale()()))); //4
		customItemData.CustomDataStrings.Add(L""); //5
		customItemData.CustomDataStrings.Add(L""); //6
		customItemData.CustomDataStrings.Add(L"SDOTU"); //7
		customItemData.CustomDataStrings.Add(FString(std::to_string(dino->bUsesGender()()))); //8
		customItemData.CustomDataStrings.Add(L"0"); //9
		customItemData.CustomDataStrings.Add(GetBlueprintShort(dino)); //10
		customItemData.CustomDataStrings.Add(L""); //11
		customItemData.CustomDataStrings.Add(FString(std::to_string(dino->bPreventMating()()))); //12
		customItemData.CustomDataStrings.Add(FString(std::to_string(dino->bUseBabyGestation()()))); //13
		customItemData.CustomDataStrings.Add(FString(std::to_string(dino->bDebugBaby()()))); //14
		customItemData.CustomDataStrings.Add("0"); //15
		customItemData.CustomDataStrings.Add(dino->DescriptiveNameField()); //16

		customItemData.CustomDataDoubles.Doubles.Add(ArkApi::GetApiUtils().GetWorld()->TimeSecondsField() * -1);
		customItemData.CustomDataDoubles.Doubles.Add(0);

		FCustomItemByteArray dinoBytes;
		dinoBytes.Bytes = dinoData.DinoData;
		customItemData.CustomDataBytes.ByteArrays.Add(dinoBytes); //0

		if (saddle)
		{
			FCustomItemByteArray saddlebytes, emptyBytes;
			saddle->GetItemBytes(&saddlebytes.Bytes);
			customItemData.CustomDataBytes.ByteArrays.Add(emptyBytes); //1
			customItemData.CustomDataBytes.ByteArrays.Add(saddlebytes); //2
		}
	}

	return customItemData;
}

// False if the dino had to be destroyed, so the caller doesn't use it or report success
bool HandleStryder(APrimalDinoCharacter* dino, int stryderhead, int stryderchest)
{
	UPrimalInventoryComponent* dino_inventory = dino->MyInventoryComponentField();
	if (dino_inventory == nullptr)
		return true;

	if (stryderhead >= 0 && stryderhead < 4)
	{
		FString attachmentBP("");
		switch (stryderhead)
		{
		case 0:
			attachmentBP = L"Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderHarvester.PrimalItemArmor_TekStriderHarvester'";
			break;
		case 1:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderSilenceCannon.PrimalItemArmor_TekStriderSilenceCannon'";
			break;
		case 2:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderMachinegun.PrimalItemArmor_TekStriderMachinegun'";
			break;
		case 3:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderRadar.PrimalItemArmor_TekStriderRadar'";
			break;
		}

		UPrimalItem* head = dino_inventory->GetEquippedItemOfType(EPrimalEquipmentType::Hat);
		if (head)
		{
			head->bForceDropDestruction().Set(true);
			head->RemoveItemFromInventory(true, false);

			UClass* attachment_class = UVictoryCore::BPLoadClass(&attachmentBP);
			UPrimalItem* item = UPrimalItem::AddNewItem(attachment_class, dino_inventory, true, true, 1, true, 1, false, 0, false, nullptr, 0, false, false);
			if (item)
			{
				UProperty* setHeadAttachment = dino->FindProperty(FName("set head attachment", EFindName::FNAME_Add));
				if (setHeadAttachment)
					setHeadAttachment->Set(dino, true);

				UProperty* headAttachmentIndex = dino->FindProperty(FName("head attachment index", EFindName::FNAME_Add));
				if (headAttachmentIndex)
					headAttachmentIndex->Set(dino, stryderhead);
			}
			else
			{
				dino->Destroy(false, false);
				return false;
			}
		}
	}

	if (stryderchest >= 0 && stryderchest < 4)
	{
		FString attachmentBP("");
		switch (stryderchest)
		{
		case 0:
			attachmentBP = L"Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderShield.PrimalItemArmor_TekStriderShield'";
			break;
		case 1:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderOnesidedShield.PrimalItemArmor_TekStriderOnesidedShield'";
			break;
		case 2:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderLargeCannon.PrimalItemArmor_TekStriderLargeCannon'";
			break;
		case 3:
			attachmentBP = "Blueprint'/Game/Genesis2/CoreBlueprints/Items/Saddle/PrimalItemArmor_TekStriderSaddlebags.PrimalItemArmor_TekStriderSaddlebags'";
			break;
		}

		UPrimalItem* chest = dino_inventory->GetEquippedItemOfType(EPrimalEquipmentType::Shirt);
		if (chest)
		{
			chest->bForceDropDestruction().Set(true);
			chest->RemoveItemFromInventory(true, false);

			UClass* attachment_class = UVictoryCore::BPLoadClass(&attachmentBP);
			UPrimalItem* item = UPrimalItem::AddNewItem(attachment_class, dino_inventory, true, true, 1, true, 1, false, 0, false, nullptr, 0, false, false);
			if (item)
			{
				UProperty* setChestAttachment = dino->FindProperty(FName("set chest attachment", EFindName::FNAME_Add));
				if (setChestAttachment)
					setChestAttachment->Set(dino, true);

				UProperty* chestAttachmentIndex = dino->FindProperty(FName("chest attachment index", EFindName::FNAME_Add));
				if (chestAttachmentIndex)
					chestAttachmentIndex->Set(dino, stryderchest);
			}
			else
			{
				dino->Destroy(false, false);
				return false;
			}
		}
	}

	return true;
}

void HandleGacha(APrimalDinoCharacter* dino, nlohmann::json resourceOverrides)
{
	if (resourceOverrides.empty())
		return;

	struct Gacha_ResourceStruct
	{
		UClass* Class;
		float BaseQuantity;
	};

	TArray<Gacha_ResourceStruct> overrides;
	for (auto Iter = resourceOverrides.begin(); Iter != resourceOverrides.end(); ++Iter)
	{
		// Runs after the points were taken: skip a bad entry instead of throwing or writing a null class
		FString resource_blueprint(Iter.key());
		UClass* resource_class = UVictoryCore::BPLoadClass(&resource_blueprint);
		if (resource_class == nullptr || !Iter.value().is_number())
		{
			Log::GetLog()->error("({} {}) Skipping GachaResources entry {}: blueprint can't be loaded or amount isn't a number",
				__FILE__, __FUNCTION__, Iter.key());
			continue;
		}

		overrides.Emplace(Gacha_ResourceStruct{ resource_class, Iter.value().get<float>() });
	}

	UProperty* resourceProduction = dino->FindProperty(FName("ResourceProduction", EFindName::FNAME_Find));
	if (resourceProduction)
	{
		if (dino->StaticClass()->HasProperty(resourceProduction))
		{
			auto* currentList = reinterpret_cast<TArray<Gacha_ResourceStruct>*>(reinterpret_cast<char*>(dino) + resourceProduction->Offset_InternalField());
			if (currentList)
			{
				int counter = 0;
				for (auto Iter = currentList->CreateIterator(); Iter; ++Iter)
				{
					if (overrides.IsValidIndex(counter))
					{
						Iter->Class = overrides[counter].Class;
						Iter->BaseQuantity = overrides[counter].BaseQuantity;
					}

					counter += 1;
				}
			}
		}
	}
}

//Spawns dino or gives in cryopod
bool ArkShop::GiveDino(AShooterPlayerController* player_controller, int level, bool neutered, std::string gender, std::string blueprint, std::string saddleblueprint, bool PreventCryo, int stryderhead, int stryderchest, nlohmann::json resourceOverrides)
{
	bool success = false;
	const FString fblueprint(blueprint.c_str());
	APrimalDinoCharacter* dino = ArkApi::GetApiUtils().SpawnDino(player_controller, fblueprint, nullptr, level, true, neutered);
	if (dino)
	{
		if (fblueprint.Contains("Blueprint'/Game/Genesis2/Dinos/TekStrider/TekStrider_Character_BP.TekStrider_Character_BP'"))
		{
			if (!HandleStryder(dino, stryderhead, stryderchest))
				return false;
		}
		else if (fblueprint.Contains("Blueprint'/Game/Extinction/Dinos/Gacha/Gacha_Character_BP.Gacha_Character_BP'"))
			HandleGacha(dino, resourceOverrides);

		if (dino->bUsesGender()())
		{
			if (strcmp(gender.c_str(), "male") == 0)
				dino->bIsFemale() = false;
			else if (strcmp(gender.c_str(), "female") == 0)
				dino->bIsFemale() = true;
		}

		if (!PreventCryo && ArkShop::config["General"].value("GiveDinosInCryopods", false))
		{
			bool Modded = config["General"].value("UseSoulTraps", false);

			FString cryo = FString(ArkShop::config["General"].value("CryoItemPath", "Blueprint'/Game/Extinction/CoreBlueprints/Weapons/PrimalItem_WeaponEmptyCryopod.PrimalItem_WeaponEmptyCryopod'"));
			if (Modded)
				cryo = FString("Blueprint'/Game/Mods/DinoStorage2/SoulTrap_DS.SoulTrap_DS'");
			if (cryo.IsEmpty())
				cryo = FString("Blueprint'/Game/Extinction/CoreBlueprints/Weapons/PrimalItem_WeaponEmptyCryopod.PrimalItem_WeaponEmptyCryopod'");

			UClass* cryo_class = UVictoryCore::BPLoadClass(&cryo);
			UPrimalItem* item = UPrimalItem::AddNewItem(cryo_class, nullptr, false, false, 0, false, 0, false, 0, false, nullptr, 0, false, false);
			if (item)
			{
				if (ArkShop::config["General"].value("CryoLimitedTime", false) && !Modded)
					item->AddItemDurability((item->ItemDurabilityField() - 3600) * -1);

				if (Modded)
					item->ItemDurabilityField() = 0.001f;

				UPrimalItem* saddle = nullptr;
				if (saddleblueprint.size() > 0)
				{
					FString fblueprint(saddleblueprint.c_str());
					UClass* saddle_class = UVictoryCore::BPLoadClass(&fblueprint);
					saddle = UPrimalItem::AddNewItem(saddle_class, nullptr, false, false, 0, false, 0, false, 0, false, nullptr, 0, false, false);
				}

				FCustomItemData customItemData = GetDinoCustomItemData(dino, saddle, Modded);
				item->SetCustomItemData(&customItemData);
				item->UpdatedItem(true);

				if (player_controller->GetPlayerInventoryComponent())
				{
					UPrimalItem* item2 = player_controller->GetPlayerInventoryComponent()->AddItemObject(item);

					if (item2)
						success = true;
				}
			}

			dino->Destroy(true, false);
		}
		else
			success = true;
	}

	return success;
}

bool ArkShop::ShouldPreventStoreUse(AShooterPlayerController* player_controller)
{
	bool preventBuying = false;

	if (player_controller && player_controller->GetPlayerCharacter())
	{
		AShooterCharacter* character = player_controller->GetPlayerCharacter();

		//Noglin Buff Cache Controlling Player
		if (config["General"].value("PreventUseNoglin", true) && !NoglinBuffClass)
		{
			try
			{
				FString buffClassString = "Blueprint'/Game/Genesis2/Dinos/BrainSlug/Buff_BrainSlugPostProccess.Buff_BrainSlugPostProccess'";
				NoglinBuffClass = UVictoryCore::BPLoadClass(&buffClassString);
			}
			catch (const std::exception& error)
			{
				Log::GetLog()->error(error.what());
			}
		}

		//Noglin Buff Cache Controlled Player
		if (config["General"].value("PreventUseNoglin", true) && !NoglinBuffClass2)
		{
			try
			{
				FString buffClassString = "Blueprint'/Game/Genesis2/Dinos/BrainSlug/Buff_BrainSlug_HumanControl.Buff_BrainSlug_HumanControl'";
				NoglinBuffClass2 = UVictoryCore::BPLoadClass(&buffClassString);
			}
			catch (const std::exception& error)
			{
				Log::GetLog()->error(error.what());
			}
		}

		//Noglin Buff Cache Controlled Dino
		if (config["General"].value("PreventUseNoglin", true) && !NoglinBuffClass3)
		{
			try
			{
				FString buffClassString = "Blueprint'/Game/Genesis2/Dinos/BrainSlug/Buff_BrainSlugControl.Buff_BrainSlugControl'";
				NoglinBuffClass3 = UVictoryCore::BPLoadClass(&buffClassString);
			}
			catch (const std::exception& error)
			{
				Log::GetLog()->error(error.what());
			}
		}

		// A class that didn't load stays null: don't ask HasBuff about nullptr
		if (!preventBuying && config["General"].value("PreventUseNoglin", true) &&
			((NoglinBuffClass && character->HasBuff(NoglinBuffClass, true)) ||
				(NoglinBuffClass2 && character->HasBuff(NoglinBuffClass2, true)) ||
				(NoglinBuffClass3 && character->HasBuff(NoglinBuffClass3, true))))
			preventBuying = true;

		if (!preventBuying && config["General"].value("PreventUseUnconscious", true) && !character->IsConscious())
			preventBuying = true;

		if (!preventBuying && config["General"].value("PreventUseHandcuffed", true) && character->CurrentWeaponField() && character->CurrentWeaponField()->AssociatedPrimalItemField())
		{
			FString WeaponName;
			character->CurrentWeaponField()->AssociatedPrimalItemField()->GetItemName(&WeaponName, false, true, nullptr);
			if (WeaponName.Contains(L"Handcuffs"))
				preventBuying = true;
		}

		if (!preventBuying && config["General"].value("PreventUseCarried", true) && character->bIsCarried()())
			preventBuying = true;
	}

	return preventBuying;
}

void RegisterLogin(AShooterPlayerController* new_player);

bool Hook_AShooterGameMode_HandleNewPlayer(AShooterGameMode* _this, AShooterPlayerController* new_player,
	UPrimalPlayerData* player_data, AShooterCharacter* player_character,
	bool is_from_login)
{
	// Every login runs through here: nothing may throw out of it, and the original always runs
	try
	{
		RegisterLogin(new_player);
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("({} {}) Unexpected error {}", __FILE__, __FUNCTION__, exception.what());
	}

	return AShooterGameMode_HandleNewPlayer_original(_this, new_player, player_data, player_character, is_from_login);
}

// Adds the player to the database and starts their timed points reward
void RegisterLogin(AShooterPlayerController* new_player)
{
	const uint64 steam_id = ArkApi::IApiUtils::GetSteamIdFromController(new_player);

	if (!ArkShop::DBHelper::IsPlayerExists(steam_id))
	{
		const bool is_added = ArkShop::database->TryAddNewPlayer(steam_id);
		if (!is_added)
		{
			return;
		}
	}

	// Read without modifying the config: a missing section or key used to throw on every login
	const nlohmann::json general = ArkShop::config.value("General", nlohmann::json::object());
	const nlohmann::json rewards = general.value("TimedPointsReward", nlohmann::json::object());

	const bool rewards_enabled = rewards.value("Enabled", false);
	if (rewards_enabled)
	{
		const int interval = rewards.value("Interval", 0);
		if (interval <= 0)
		{
			Log::GetLog()->warn("TimedPointsReward is enabled but Interval is missing or not above 0; no timed points");
			return;
		}

		ArkShop::TimedRewards::Get().AddTask(
			FString::Format("Points_{}", steam_id), steam_id, [steam_id]()
			{
				// The config may have been reloaded since login
				const nlohmann::json reward_config = ArkShop::config.value("General", nlohmann::json::object())
					.value("TimedPointsReward", nlohmann::json::object());
				const nlohmann::json groups_map = reward_config.value("Groups", nlohmann::json::object());

				const bool stack_rewards = reward_config.value("StackRewards", false);

				int high_points_amount = 0;
				for (auto group_iter = groups_map.begin(); group_iter != groups_map.end(); ++group_iter)
				{
					const FString group_name(group_iter.key().c_str());
					if (Permissions::IsPlayerInGroup(steam_id, group_name))
					{
						int points_amount = group_iter.value().value("Amount", 0);

						if (!stack_rewards)
						{
							if (points_amount > high_points_amount)
							{
								high_points_amount = points_amount;
							}
						}
						else
						{
							high_points_amount += points_amount;
						}
					}
				}

				if (high_points_amount <= 0)
				{
					return;
				}

				ArkShop::Points::AddPoints(high_points_amount, steam_id);
			},
			interval);
	}
}

void Hook_AShooterGameMode_Logout(AShooterGameMode* _this, AController* exiting)
{
	// Remove player from the online list

	const uint64 steam_id = ArkApi::IApiUtils::GetSteamIdFromController(exiting);

	ArkShop::TimedRewards::Get().RemovePlayer(steam_id);

	AShooterGameMode_Logout_original(_this, exiting);
}

FString ArkShop::GetText(const std::string& str)
{
	return GetText(str, "No message");
}

FString ArkShop::GetText(const std::string& str, const std::string& fallback)
{
	// Look the message up without modifying the config, and without throwing if Messages or the entry
	// is missing or not a string
	const auto messages = config.find("Messages");
	if (messages != config.end() && messages->is_object())
	{
		const auto message = messages->find(str);
		if (message != messages->end() && message->is_string())
			return FString(ArkApi::Tools::Utf8Decode(message->get<std::string>()));
	}

	return FString(ArkApi::Tools::Utf8Decode(fallback));
}

int ArkShop::GetItemsPerPage()
{
	const auto general = config.find("General");
	if (general != config.end() && general->is_object())
	{
		const auto setting = general->find("ItemsPerPage");
		if (setting != general->end() && setting->is_number_integer() && setting->get<long long>() > 0)
			return static_cast<int>((std::min)(setting->get<long long>(), 1000LL));
	}

	return 20;
}

FString ArkShop::ConfigErrorText()
{
	return GetText("ConfigError", "<RichColor Color=\"1, 0, 0, 1\">This isn't set up correctly. Please tell an admin.</>");
}

bool ArkShop::MultiplyAmount(long long value, long long amount, int& out)
{
	// Both come from ints, so the 64-bit product can't overflow
	const long long result = value * amount;
	if (result < 0 || result > (std::numeric_limits<int>::max)())
		return false;

	out = static_cast<int>(result);
	return true;
}

bool ArkShop::IsAmountAllowed(AShooterPlayerController* player_controller, int amount)
{
	long long max_amount = 1000;
	const auto general = config.find("General");
	if (general != config.end() && general->is_object())
	{
		const auto setting = general->find("MaxAmountPerCommand");
		if (setting != general->end() && setting->is_number_integer() && setting->get<long long>() > 0)
			max_amount = setting->get<long long>();
	}

	if (amount <= max_amount)
		return true;

	ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
		*GetText("AmountTooHigh", "<RichColor Color=\"1, 0, 0, 1\">The amount can't be higher than {0}</>"), max_amount);
	return false;
}

bool ArkShop::ResolveItems(AShooterPlayerController* player_controller, const nlohmann::json& entry, const char* key,
	int amount, std::vector<ResolvedItem>& out)
{
	out.clear();

	try
	{
		const nlohmann::json entries = entry.value(key, nlohmann::json::array());
		if (!entries.is_array())
		{
			throw std::runtime_error("the item list isn't an array");
		}

		for (const auto& item : entries)
		{
			ResolvedItem resolved;
			resolved.quality = item.value("Quality", 0.f);
			resolved.force_blueprint = item.value("ForceBlueprint", false);
			resolved.armor = item.value("Armor", 0);
			resolved.durability = item.value("Durability", 0);
			resolved.damage = item.value("Damage", 0);

			const int default_amount = item.value("Amount", 1);
			const std::string blueprint = item.value("Blueprint", "");
			FString fblueprint(blueprint.c_str());

			resolved.item_class = UVictoryCore::BPLoadClass(&fblueprint);
			if (resolved.item_class == nullptr || default_amount <= 0 ||
				!MultiplyAmount(default_amount, amount, resolved.total_amount))
			{
				Log::GetLog()->error("({} {}) Item has a blueprint that can't be loaded or a bad amount: {}", __FILE__, __FUNCTION__, blueprint);
				ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
				return false;
			}

			UPrimalItem* item_cdo = static_cast<UPrimalItem*>(resolved.item_class->GetDefaultObject(true));
			if (item_cdo)
			{
				resolved.stacks_in_one = item_cdo->GetMaxItemQuantity(ArkApi::GetApiUtils().GetWorld()) <= 1;
			}

			out.push_back(resolved);
		}
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("({} {}) Item list has an invalid entry: {}", __FILE__, __FUNCTION__, exception.what());
		ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
		return false;
	}

	return true;
}

void ArkShop::GiveItems(UPrimalInventoryComponent* inventory, const std::vector<ResolvedItem>& items)
{
	for (const auto& item : items)
	{
		if (item.stacks_in_one)
		{
			TArray<UPrimalItem*> out_items{};
			for (int i = 0; i < item.total_amount; ++i)
			{
				UPrimalItem* new_item = UPrimalItem::AddNewItem(
					item.item_class,
					inventory,
					false,
					false,
					item.quality,
					!item.force_blueprint,
					1,
					item.force_blueprint,
					0,
					false,
					nullptr,
					0,
					false,
					false
				);
				if (new_item != nullptr)
				{
					out_items.Add(new_item);
				}
			}
			ApplyItemStats(out_items, item.armor, item.durability, item.damage);
		}
		else
		{
			inventory->IncrementItemTemplateQuantity(item.item_class, item.total_amount, true,
				item.force_blueprint, nullptr, nullptr, false, false, false, false, true, false, true);
		}
	}
}

bool ArkShop::BuildCommands(AShooterPlayerController* player_controller, uint64 steam_id, const nlohmann::json& entry,
	const char* key, std::vector<ShopCommand>& out)
{
	out.clear();

	try
	{
		const nlohmann::json entries = entry.value(key, nlohmann::json::array());
		if (!entries.is_array())
		{
			throw std::runtime_error("the command list isn't an array");
		}

		for (const auto& item : entries)
		{
			const std::string command = item.value("Command", "");

			ShopCommand shop_command;
			shop_command.command = fmt::format(
				command, fmt::arg("steamid", steam_id),
				fmt::arg("playerid", ArkApi::GetApiUtils().GetPlayerID(player_controller)),
				fmt::arg("tribeid", ArkApi::GetApiUtils().GetTribeID(player_controller))
			).c_str();
			shop_command.exec_as_admin = item.value("ExecuteAsAdmin", false);

			out.push_back(shop_command);
		}
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("({} {}) Couldn't prepare the commands for {}: {}", __FILE__, __FUNCTION__, steam_id, exception.what());
		ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
		return false;
	}

	return true;
}

void ArkShop::RunCommands(AShooterPlayerController* player_controller, std::vector<ShopCommand>& commands)
{
	for (auto& shop_command : commands)
	{
		const bool was_admin = player_controller->bIsAdmin()();

		if (!was_admin && shop_command.exec_as_admin)
			player_controller->bIsAdmin() = true;

		FString command_output;
		((APlayerController*)player_controller)->ConsoleCommand(&command_output, &shop_command.command, false);

		if (!was_admin && shop_command.exec_as_admin)
			player_controller->bIsAdmin() = false;
	}
}

bool ArkShop::IsStoreEnabled(AShooterPlayerController* player_controller)
{
	if (!store_enabled)
	{
		ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *closed_store_reason);
		return false;
	}
	return true;
}

void ArkShop::ToogleStore(bool enabled, const FString& reason)
{
	store_enabled = enabled;
	closed_store_reason = reason;
}

void ReadConfig()
{
	const std::string config_path = ArkApi::Tools::GetCurrentDir() + "/ArkApi/Plugins/ArkShop/config.json";
	std::ifstream file{ config_path };
	if (!file.is_open())
	{
		throw std::runtime_error("Can't open config.json");
	}

	// Parse into a copy: a syntax error used to leave the live config half read (no Messages, no sections
	// after the error) until the next good reload
	nlohmann::json new_config;
	file >> new_config;
	file.close();

	if (!new_config.is_object())
	{
		throw std::runtime_error("config.json isn't a JSON object");
	}

	ArkShop::config = std::move(new_config);
}

void ReloadConfig(APlayerController* player_controller, FString* /*unused*/, bool /*unused*/)
{
	auto* shooter_controller = static_cast<AShooterPlayerController*>(player_controller);

	try
	{
		ReadConfig();

		if (ArkApi::Tools::IsPluginLoaded("ArkShopUI"))
			ArkShopUI::Reload();
	}
	catch (const std::exception& error)
	{
		ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Red, "Failed to reload config");

		Log::GetLog()->error(error.what());
		return;
	}

	ArkApi::GetApiUtils().SendServerMessage(shooter_controller, FColorList::Green, "Reloaded config");
}

void ReloadConfigRcon(RCONClientConnection* rcon_connection, RCONPacket* rcon_packet, UWorld* /*unused*/)
{
	FString reply;

	try
	{
		ReadConfig();

		if (ArkApi::Tools::IsPluginLoaded("ArkShopUI"))
			ArkShopUI::Reload();
	}
	catch (const std::exception& error)
	{
		Log::GetLog()->error(error.what());

		reply = error.what();
		rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
		return;
	}

	reply = "Reloaded config";
	rcon_connection->SendMessageW(rcon_packet->Id, 0, &reply);
}

void ShowHelp(AShooterPlayerController* player_controller, FString* /*unused*/, EChatSendMode::Type /*unused*/)
{
	const FString help = ArkShop::GetText("HelpMessage");
	if (help != ArkApi::Tools::Utf8Decode("No message").c_str())
	{
		const float display_time = ArkShop::config["General"].value("ShopDisplayTime", 15.0f);
		const float text_size = ArkShop::config["General"].value("ShopTextSize", 1.3f);
		ArkApi::GetApiUtils().SendNotification(player_controller, FColorList::Green, text_size, display_time, nullptr,
			*help);
	}
}

// Set once Load got past reading the config, so Unload knows there is something to remove
bool load_started = false;

void Load()
{
	Log::Get().Init("ArkShop");

	// An exception thrown out of DllMain takes down the server start. With no usable config the plugin
	// stays loaded but does nothing; fix config.json and restart.
	try
	{
		ReadConfig();
	}
	catch (const std::exception& error)
	{
		Log::GetLog()->critical("ArkShop not started, config.json couldn't be read: {}", error.what());
		return;
	}

	load_started = true;

	try
	{
		const auto& mysql_conf = ArkShop::config["Mysql"];

		const bool use_mysql = mysql_conf.value("UseMysql", false);
		if (use_mysql)
		{
			ArkShop::database = std::make_unique<MySql>(
				mysql_conf.value("MysqlHost", ""),
				mysql_conf.value("MysqlUser", ""),
				mysql_conf.value("MysqlPass", ""),
				mysql_conf.value("MysqlDB", ""),
				mysql_conf.value("MysqlPlayersTable", "ArkShopPlayers"),
				mysql_conf.value("MysqlPort", 3306));
		}
		else
		{
			const std::string db_path = ArkShop::config["General"].value("DbPathOverride", "");
			ArkShop::database = std::make_unique<SqlLite>(db_path);
		}

		ArkShop::Points::Init();
		ArkShop::Store::Init();
		ArkShop::Kits::Init();
		ArkShop::StoreSell::Init();

		//Discord Functions
		const auto& discord_config = ArkShop::config["General"].value("Discord", nlohmann::json::object());

		ArkShop::discord_enabled = discord_config.value("Enabled", false);
		ArkShop::discord_sender_name = discord_config.value("SenderName", "");
		ArkShop::discord_webhook_url = discord_config.value("URL", "").c_str();

		const FString help = ArkShop::GetText("HelpCmd");
		if (help != ArkApi::Tools::Utf8Decode("No message").c_str())
		{
			ArkApi::GetCommands().AddChatCommand(help, ArkShop::Guard(&ShowHelp, "ShowHelp"));
		}

		ArkApi::GetHooks().SetHook("AShooterGameMode.HandleNewPlayer_Implementation", &Hook_AShooterGameMode_HandleNewPlayer, &AShooterGameMode_HandleNewPlayer_original);
		ArkApi::GetHooks().SetHook("AShooterGameMode.Logout", &Hook_AShooterGameMode_Logout, &AShooterGameMode_Logout_original);

		ArkApi::GetCommands().AddConsoleCommand("ArkShop.Reload", ArkShop::Guard(&ReloadConfig, "ReloadConfig"));
		ArkApi::GetCommands().AddRconCommand("ArkShop.Reload", ArkShop::Guard(&ReloadConfigRcon, "ReloadConfigRcon"));
	}
	catch (const std::exception& error)
	{
		Log::GetLog()->critical("ArkShop failed to start: {}", error.what());
	}
}

void Unload()
{
	// Nothing was registered if Load stopped at the config
	if (!load_started)
		return;

	const FString help = ArkShop::GetText("HelpCmd");
	if (help != ArkApi::Tools::Utf8Decode("No message").c_str())
	{
		ArkApi::GetCommands().RemoveChatCommand(help);
	}

	ArkApi::GetHooks().DisableHook("AShooterGameMode.HandleNewPlayer_Implementation", &Hook_AShooterGameMode_HandleNewPlayer);
	ArkApi::GetHooks().DisableHook("AShooterGameMode.Logout", &Hook_AShooterGameMode_Logout);

	ArkApi::GetCommands().RemoveConsoleCommand("ArkShop.Reload");
	ArkApi::GetCommands().RemoveRconCommand("ArkShop.Reload");

	ArkShop::Points::Unload();
	ArkShop::Store::Unload();
	ArkShop::Kits::Unload();

	ArkShop::StoreSell::Unload();
}

extern "C" __declspec(dllexport) void Plugin_Unload()
{
	// Stop threads here
	ArkApi::GetCommands().RemoveOnTimerCallback("RewardTimer");
}

BOOL APIENTRY DllMain(HMODULE /*hModule*/, DWORD ul_reason_for_call, LPVOID /*lpReserved*/)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
		Load();
		break;
	case DLL_PROCESS_DETACH:
		Unload();
		break;
	}
	return TRUE;
}