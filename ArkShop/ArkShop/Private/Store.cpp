#include <Store.h>

#include <Points.h>
#include <ArkPermissions.h>

#include "ArkShop.h"
#include "DBHelper.h"
#include "ShopLog.h"
#include "ArkShopUIHelper.h"
#include "Kits.h"

namespace ArkShop::Store
{
	/**
	 * \brief Buy an item from shop
	 */
	bool BuyItem(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry, uint64 steam_id,
		int amount)
	{
		if (amount <= 0)
		{
			amount = 1;
		}

		if (!IsAmountAllowed(player_controller, amount))
		{
			return false;
		}

		// 64-bit, so a large amount can't wrap the price around to something cheap
		const int price = item_entry.value("Price", 0);
		int final_price;
		if (price <= 0 || !MultiplyAmount(price, amount, final_price))
		{
			return false;
		}

		UPrimalInventoryComponent* inventory = player_controller->GetPlayerInventoryComponent();
		if (inventory == nullptr)
		{
			return false;
		}

		// Resolve every item before taking any points: a misspelled blueprint used to take the points and give nothing
		struct PreparedItem
		{
			UClass* item_class = nullptr;
			float quality = 0.f;
			bool force_blueprint = false;
			int total_amount = 0;
			bool stacks_in_one = false;
			int armor = 0;
			int durability = 0;
			int damage = 0;
		};

		std::vector<PreparedItem> prepared;
		for (const auto& item : item_entry.value("Items", nlohmann::json::array()))
		{
			PreparedItem prepared_item;
			prepared_item.quality = item.value("Quality", 0.f);
			prepared_item.force_blueprint = item.value("ForceBlueprint", false);
			prepared_item.armor = item.value("Armor", 0);
			prepared_item.durability = item.value("Durability", 0);
			prepared_item.damage = item.value("Damage", 0);

			const int default_amount = item.value("Amount", 1);
			std::string blueprint = item.value("Blueprint", "");
			FString fblueprint(blueprint.c_str());

			prepared_item.item_class = UVictoryCore::BPLoadClass(&fblueprint);
			if (prepared_item.item_class == nullptr || default_amount <= 0 ||
				!MultiplyAmount(default_amount, amount, prepared_item.total_amount))
			{
				Log::GetLog()->error("({} {}) Shop item has a blueprint that can't be loaded or a bad amount: {}", __FILE__, __FUNCTION__, blueprint);
				ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
				return false;
			}

			UPrimalItem* item_cdo = static_cast<UPrimalItem*>(prepared_item.item_class->GetDefaultObject(true));
			if (item_cdo)
			{
				prepared_item.stacks_in_one = item_cdo->GetMaxItemQuantity(ArkApi::GetApiUtils().GetWorld()) <= 1;
			}

			prepared.push_back(prepared_item);
		}

		// Takes the points only if the balance covers them, in one statement
		if (!Points::SpendPoints(final_price, steam_id))
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
			return false;
		}

		for (const auto& prepared_item : prepared)
		{
			if (prepared_item.stacks_in_one)
			{
				TArray<UPrimalItem*> out_items{};
				for (int i = 0; i < prepared_item.total_amount; ++i)
				{
					UPrimalItem* new_item = UPrimalItem::AddNewItem(
						prepared_item.item_class,
						inventory,
						false,
						false,
						prepared_item.quality,
						!prepared_item.force_blueprint,
						1,
						prepared_item.force_blueprint,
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
				ApplyItemStats(out_items, prepared_item.armor, prepared_item.durability, prepared_item.damage);
			}
			else
			{
				inventory->IncrementItemTemplateQuantity(prepared_item.item_class, prepared_item.total_amount, true,
					prepared_item.force_blueprint, nullptr, nullptr, false, false, false, false, true, false, true);
			}
		}

		ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
			*GetText("BoughtItem"));

		return true;
	}

	/**
	* \brief Buy an unlockengram from shop
	*/
	bool UnlockEngram(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry,
		uint64 steam_id)
	{
		bool success = false;
		const int price = item_entry.value("Price", 0);

		// Checked before taking any points
		auto* cheat_manager = static_cast<UShooterCheatManager*>(player_controller->CheatManagerField());
		if (cheat_manager == nullptr)
		{
			Log::GetLog()->error("({} {}) No cheat manager for {}; engram not unlocked", __FILE__, __FUNCTION__, steam_id);
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
			return false;
		}

		if (Points::SpendPoints(price, steam_id))
		{
			for (const auto& item : item_entry.value("Items", nlohmann::json::array()))
			{
				const std::string blueprint = item.value("Blueprint", "");
				FString fblueprint(blueprint);

				cheat_manager->UnlockEngram(&fblueprint);
			}

			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BoughtItem"));

			success = true;
		}
		else
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
		}

		return success;
	}

	/**
	* \brief Buy an Command from shop
	*/
	bool BuyCommand(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry,
		uint64 steam_id)
	{
		bool success = false;
		const int price = item_entry.value("Price", 0);

		// Format the commands before taking any points: a bad placeholder used to throw after the points were spent
		std::vector<std::pair<FString, bool>> commands;
		try
		{
			for (const auto& item : item_entry.value("Items", nlohmann::json::array()))
			{
				const std::string command = item.value("Command", "");

				FString fcommand = fmt::format(
					command, fmt::arg("steamid", steam_id),
					fmt::arg("playerid", ArkApi::GetApiUtils().GetPlayerID(player_controller)),
					fmt::arg("tribeid", ArkApi::GetApiUtils().GetTribeID(player_controller))
				).c_str();

				commands.emplace_back(fcommand, item.value("ExecuteAsAdmin", false));
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("({} {}) Couldn't prepare the commands for {}: {}", __FILE__, __FUNCTION__, steam_id, exception.what());
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
			return false;
		}

		if (Points::SpendPoints(price, steam_id))
		{
			for (auto& [fcommand, exec_as_admin] : commands)
			{
				const bool was_admin = player_controller->bIsAdmin()();

				if (!was_admin && exec_as_admin)
					player_controller->bIsAdmin() = true;

				FString result;
				((APlayerController*)player_controller)->ConsoleCommand(&result, &fcommand, false);

				if (!was_admin && exec_as_admin)
					player_controller->bIsAdmin() = false;
			}

			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BoughtItem"));

			success = true;
		}
		else
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
		}

		return success;
	}

	/**
	* \brief Buy a dino from shop
	*/
	bool BuyDino(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry, uint64 steam_id)
	{
		bool success = false;

		const int price = item_entry.value("Price", 0);
		const int level = item_entry.value("Level", 1);
		const bool neutered = item_entry.value("Neutered", false);
		std::string gender = item_entry.value("Gender", "random");
		std::string saddleblueprint = item_entry.value("SaddleBlueprint", "");
		std::string blueprint = item_entry.value("Blueprint", "");
		bool preventCryo = item_entry.value("PreventCryo", false);
		const int stryderhead = item_entry.value("StryderHead", -1);
		const int stryderchest = item_entry.value("StryderChest", -1);
		nlohmann::json resourceoverrides = item_entry.value("GachaResources", nlohmann::json());

		if (Points::SpendPoints(price, steam_id))
		{
			success = ArkShop::GiveDino(player_controller, level, neutered, gender, blueprint, saddleblueprint, preventCryo, stryderhead, stryderchest, resourceoverrides);
		}
		else
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("NoPoints"));
			return success;
		}

		if (success)
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("BoughtDino"));
		else
		{
			// Quietly: AddPoints would also send "You have received points", and TotalSpent goes back down
			Points::RefundPoints(price, steam_id);
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("RefundError"));
		}

		return success;
	}

	/**
	* \brief Buy a beacon from shop
	*/
	bool BuyBeacon(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry,
		uint64 steam_id)
	{
		bool success = false;

		const int price = item_entry.value("Price", 0);
		std::string class_name = item_entry.value("ClassName", "");

		// Checked before taking any points
		auto* cheatManager = static_cast<UShooterCheatManager*>(player_controller->CheatManagerField());
		if (cheatManager == nullptr)
		{
			Log::GetLog()->error("({} {}) No cheat manager for {}; beacon not summoned", __FILE__, __FUNCTION__, steam_id);
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *ConfigErrorText());
			return false;
		}

		if (Points::SpendPoints(price, steam_id))
		{
			FString fclass_name(class_name.c_str());

			cheatManager->Summon(&fclass_name);

			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BoughtBeacon"));

			success = true;
		}
		else
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
		}

		return success;
	}

	/**
	* \brief Buy experience from shop
	*/
	bool BuyExperience(AShooterPlayerController* player_controller, const nlohmann::basic_json<>& item_entry,
		uint64 steam_id)
	{
		bool success = false;

		const int price = item_entry.value("Price", 0);
		const float amount = item_entry.value("Amount", 1);
		const bool give_to_dino = item_entry.value("GiveToDino", false);

		if (!give_to_dino && ArkApi::IApiUtils::IsRidingDino(player_controller))
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("RidingDino"));
			return false;
		}

		if (Points::SpendPoints(price, steam_id))
		{
			player_controller->AddExperience(amount, false, true);

			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BoughtExp"));

			success = true;
		}
		else
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("NoPoints"));
		}

		return success;
	}

	bool Buy(AShooterPlayerController* player_controller, const FString& item_id, int amount)
	{
		if (ArkApi::IApiUtils::IsPlayerDead(player_controller))
		{
			return false;
		}

		if (amount <= 0)
		{
			amount = 1;
		}

		bool success = false;

		const uint64 steam_id = ArkApi::IApiUtils::GetSteamIdFromController(player_controller);

		if (DBHelper::IsPlayerExists(steam_id))
		{
			const auto& items_list = config["ShopItems"];

			auto item_entry_iter = items_list.find(item_id.ToString());
			if (item_entry_iter == items_list.end())
			{
				ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("WrongId"));
				return false;
			}

			auto item_entry = item_entry_iter.value();

			const std::string type = item_entry.value("Type", "");

			// Check if player has permisson to buy this

			const std::string permissions = item_entry.value("Permissions", "");
			if (!permissions.empty())
			{
				const FString fpermissions(permissions);

				TArray<FString> groups;
				fpermissions.ParseIntoArray(groups, L",", true);

				bool has_permissions = false;

				for (const auto& group : groups)
				{
					if (Permissions::IsPlayerInGroup(steam_id, group))
					{
						has_permissions = true;
						break;
					}
				}

				if (!has_permissions)
				{
					ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
						*GetText("NoPermissionsStore"), type);
					return false;
				}
			}

			const int min_level = item_entry.value("MinLevel", 1);
			const int max_level = item_entry.value("MaxLevel", 999);

			// No character while spectating or mid-respawn
			auto* primal_character = static_cast<APrimalCharacter*>(player_controller->GetPlayerCharacter());
			UPrimalCharacterStatusComponent* char_component = primal_character != nullptr
				? primal_character->MyCharacterStatusComponentField()
				: nullptr;
			if (char_component == nullptr)
			{
				return false;
			}

			const int level = char_component->BaseCharacterLevelField() + char_component->ExtraCharacterLevelField();
			if (level < min_level || level > max_level)
			{
				ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
					*GetText("BadLevel"), min_level, max_level);
				return false;
			}

			if (type == "item")
			{
				success = BuyItem(player_controller, item_entry, steam_id, amount);
			}
			else if (type == "dino")
			{
				success = BuyDino(player_controller, item_entry, steam_id);
			}
			else if (type == "beacon")
			{
				success = BuyBeacon(player_controller, item_entry, steam_id);
			}
			else if (type == "experience")
			{
				success = BuyExperience(player_controller, item_entry, steam_id);
			}
			else if (type == "unlockengram")
			{
				success = UnlockEngram(player_controller, item_entry, steam_id);
			}
			else if (type == "command")
			{
				success = BuyCommand(player_controller, item_entry, steam_id);
			}

			if (success)
			{
				int final_price = 0;
				MultiplyAmount(item_entry.value("Price", 0), type == "item" ? amount : 1, final_price);

				const std::wstring log = fmt::format(TEXT("[{}] {}({}) Bought item: '{}' Amount: {} Total Spent Points: {}"),
					*ArkShop::SetMapName(),
					*ArkApi::IApiUtils::GetSteamName(player_controller),
					steam_id,
					*item_id, amount,
					final_price);

				ShopLog::GetLog()->info(ArkApi::Tools::Utf8Encode(log));
				ArkShop::PostToDiscord(log);
			}
		}

		return success;
	}

	// Chat callbacks

	void ChatBuy(AShooterPlayerController* player_controller, FString* message, EChatSendMode::Type /*unused*/)
	{
		if (!IsStoreEnabled(player_controller))
			return;

		if (ShouldPreventStoreUse(player_controller))
			return;

		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(1))
		{
			int amount = 0;

			if (parsed.IsValidIndex(2))
			{
				try
				{
					amount = std::stoi(*parsed[2]);
				}
				catch (const std::exception&)
				{
					return;
				}
			}

			Buy(player_controller, parsed[1], amount);
		}
		else
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("BuyUsage"));
		}
	}

	void ShowItems(AShooterPlayerController* player_controller, FString* message, EChatSendMode::Type /*unused*/)
	{
		if (ArkApi::Tools::IsPluginLoaded("ArkShopUI"))
		{
			if (ArkShopUI::RequestUI(player_controller))
			{
				uint64 steam_id = ArkApi::GetApiUtils().GetSteamIdFromController(player_controller);
				if (steam_id > 0)
				{
					int points = Points::GetPoints(steam_id);
					ArkShopUI::UpdatePoints(steam_id, points);

					ArkShop::Kits::InitKitData(steam_id);
				}
				return;
			}
		}

		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		int page = 0;

		if (parsed.IsValidIndex(1))
		{
			try
			{
				page = std::stoi(*parsed[1]) - 1;
			}
			catch (const std::exception&)
			{
				return;
			}
		}
		else
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"),
				*GetText("ShopUsage"));
		}

		if (page < 0)
		{
			return;
		}

		const auto& items_list = config["ShopItems"];

		const int items_per_page = GetItemsPerPage();
		const float display_time = config["General"].value("ShopDisplayTime", 15.0f);
		const float text_size = config["General"].value("ShopTextSize", 1.3f);

		// 64-bit: a large page number used to wrap around
		const long long start_index_64 = static_cast<long long>(page) * items_per_page;
		if (start_index_64 >= static_cast<long long>(items_list.size()))
		{
			return;
		}

		auto start = items_list.begin();
		const size_t start_index = static_cast<size_t>(start_index_64);
		advance(start, start_index);

		FString store_str = "";

		for (auto iter = start; iter != items_list.end(); ++iter)
		{
			const size_t i = distance(items_list.begin(), iter);
			if (i == start_index + items_per_page)
			{
				break;
			}

			auto item = iter.value();

			const int price = item.value("Price", 0);
			const std::string type = item.value("Type", "");
			const std::wstring description = ArkApi::Tools::Utf8Decode(item.value("Description", "No description"));

			if (type == "dino")
			{
				const int level = item.value("Level", 1);

				store_str += FString::Format(*GetText("StoreListDino"), i + 1, description, level,
					ArkApi::Tools::Utf8Decode(iter.key()), price);
			}
			else
			{
				store_str += FString::Format(*GetText("StoreListItem"), i + 1, description,
					ArkApi::Tools::Utf8Decode(iter.key()),
					price);
			}
		}

		store_str = FString::Format(*GetText("StoreListFormat"), *store_str);

		ArkApi::GetApiUtils().SendNotification(player_controller, FColorList::Green, text_size, display_time, nullptr,
			*store_str);

		FString shopmessage = GetText("ShopMessage");
		if (shopmessage != ArkApi::Tools::Utf8Decode("No message").c_str())
		{
			shopmessage = FString::Format(*shopmessage, page + 1,
				items_list.size() % items_per_page == 0
				? items_list.size() / items_per_page
				: items_list.size() / items_per_page + 1);
			ArkApi::GetApiUtils().SendNotification(player_controller, FColorList::Green, text_size, display_time,
				nullptr,
				*shopmessage);
		}
	}

	bool findCaseInsensitive(std::wstring data, std::wstring toSearch, size_t pos = 0)
	{
		std::transform(data.begin(), data.end(), data.begin(), ::tolower);
		std::transform(toSearch.begin(), toSearch.end(), toSearch.begin(), ::tolower);

		if (data.find(toSearch, pos) != std::wstring::npos)
			return true;
		else
			return false;
	}

	void FindItems(AShooterPlayerController* player_controller, FString* message, EChatSendMode::Type /*unused*/)
	{
		std::wstring searchTerm;
		TArray<FString> parsed;
		message->ParseIntoArray(parsed, L" ", true);

		if (parsed.IsValidIndex(1))
		{
			searchTerm = ArkApi::Tools::Utf8Decode(parsed[1].ToString());
		}
		else
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("ShopFindUsage"));
			return;
		}

		const auto& items_list = config["ShopItems"];

		const int items_per_page = GetItemsPerPage();
		const float display_time = config["General"].value("ShopDisplayTime", 15.0f);
		const float text_size = config["General"].value("ShopTextSize", 1.3f);

		FString store_str = "";

		int count = 0;
		for (auto iter = items_list.begin(); iter != items_list.end(); ++iter)
		{
			bool found = false;

			const size_t i = distance(items_list.begin(), iter);

			auto item = iter.value();
			std::wstring key = ArkApi::Tools::Utf8Decode(iter.key());
			if (findCaseInsensitive(key, searchTerm))
				found = true;

			const int price = item.value("Price", 0);
			const std::string type = item.value("Type", "");
			const std::wstring description = ArkApi::Tools::Utf8Decode(item.value("Description", "No description"));

			if (!found && findCaseInsensitive(description, searchTerm))
				found = true;

			if (found)
			{
				if (count >= items_per_page)
				{
					store_str += FString::Format(*GetText("ShopFindTooManyResults"));
					break;
				}
				if (type == "dino")
				{
					const int level = item.value("Level", 1);

					store_str += FString::Format(*GetText("StoreListDino"), i + 1, description, level,
						ArkApi::Tools::Utf8Decode(iter.key()), price);
				}
				else
				{
					store_str += FString::Format(*GetText("StoreListItem"), i + 1, description,
						ArkApi::Tools::Utf8Decode(iter.key()),
						price);
				}

				count++;
			}
		}

		if (store_str.IsEmpty())
		{
			ArkApi::GetApiUtils().SendChatMessage(player_controller, GetText("Sender"), *GetText("ShopFindNotFound"));
		}
		else
		{
			store_str = FString::Format(*GetText("StoreListFormat"), *store_str);

			ArkApi::GetApiUtils().SendNotification(player_controller, FColorList::Green, text_size, display_time, nullptr,
				*store_str);
		}
	}

	bool IsStoreEnabled(AShooterPlayerController* player_controller)
	{
		return ArkShop::IsStoreEnabled(player_controller);
	}

	void ToogleStore(bool enabled, const FString& reason)
	{
		ArkShop::ToogleStore(enabled, reason);
	}

	void Init()
	{
		auto& commands = ArkApi::GetCommands();

		commands.AddChatCommand(GetText("BuyCmd"), ArkShop::Guard(&ChatBuy, "ChatBuy"));
		commands.AddChatCommand(GetText("ShopCmd"), ArkShop::Guard(&ShowItems, "ShowItems"));
		commands.AddChatCommand(GetText("ShopFindCmd"), ArkShop::Guard(&FindItems, "FindItems"));
	}

	void Unload()
	{
		auto& commands = ArkApi::GetCommands();

		commands.RemoveChatCommand(GetText("BuyCmd"));
		commands.RemoveChatCommand(GetText("ShopCmd"));
		commands.RemoveChatCommand(GetText("ShopFindCmd"));
	}
} // namespace Store // namespace ArkShop