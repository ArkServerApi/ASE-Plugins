#pragma once

#include "Database/IDatabase.h"

#include "json.hpp"

#include <functional>
#include <vector>

namespace ArkShop
{
	inline nlohmann::json config;
	inline std::unique_ptr<IDatabase> database;
	inline bool active = false;
	inline UClass* NoglinBuffClass = nullptr;
	inline UClass* NoglinBuffClass2 = nullptr;
	inline UClass* NoglinBuffClass3 = nullptr;
	inline FString MapName;

	FString SetMapName();
	float getStatValue(float StatModifier, float InitialValueConstant, float RandomizerRangeMultiplier, float StateModifierScale, bool bDisplayAsPercent);
	void ApplyItemStats(TArray<UPrimalItem*> items, int armor, int durability, int damage);
	FString GetBlueprintShort(UObjectBase* object);
	FCustomItemData GetDinoCustomItemData(APrimalDinoCharacter* dino, UPrimalItem* saddle, bool Modded);
	bool GiveDino(AShooterPlayerController* player_controller, int level, bool neutered, std::string gender, std::string blueprint, std::string saddleblueprint, bool PreventCryo, int stryderhead = -1, int stryderchest = -1, nlohmann::json resourceOverrides = "");
	bool ShouldPreventStoreUse(AShooterPlayerController* player_controller);
	FString GetText(const std::string& str);
	FString GetText(const std::string& str, const std::string& fallback);
	FString ConfigErrorText();

	/**
	 * \brief General.ItemsPerPage, never below 1 (0 used to divide by zero in /shop and end the server)
	 */
	int GetItemsPerPage();

	/**
	 * \brief Wraps a chat, console or RCON callback so an exception (a config value of the wrong type, a bad
	 * command placeholder) is logged instead of ending the server. The API calls callbacks without a try/catch.
	 */
	template <typename... Args>
	std::function<void(Args...)> Guard(void (*callback)(Args...), const char* name)
	{
		return [callback, name](Args... args)
		{
			try
			{
				if (active)
					callback(args...);
			}
			catch (const std::exception& exception)
			{
				Log::GetLog()->error("({}) Unexpected error: {}", name, exception.what());
			}
			catch (...)
			{
				Log::GetLog()->error("({}) Unexpected error", name);
			}
		};
	}

	/**
	 * \brief Multiplies a price or quantity by an amount in 64-bit. False if the result is negative or
	 * doesn't fit in an int, so an amount typed by a player can't wrap around.
	 */
	bool MultiplyAmount(long long value, long long amount, int& out);

	/**
	 * \brief Checks an amount typed by a player against General.MaxAmountPerCommand (default 1000), and
	 * tells the player if it is too high.
	 */
	bool IsAmountAllowed(AShooterPlayerController* player_controller, int amount);

	/**
	 * \brief An item ready to give: its loaded class and settings, with the quantity for the whole purchase or sale
	 */
	struct ResolvedItem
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

	/**
	 * \brief Reads the item list under key in entry (missing = no items), multiplies each Amount by amount
	 * and loads each class.
	 *
	 * Call before taking anything from the player. Returns false if an entry can't be read, its quantity
	 * doesn't fit, or its blueprint can't be loaded; the reason is logged and the player gets ConfigError.
	 */
	bool ResolveItems(AShooterPlayerController* player_controller, const nlohmann::json& entry, const char* key,
		int amount, std::vector<ResolvedItem>& out);

	/**
	 * \brief Gives resolved items to an inventory, with their Armor, Durability and Damage applied
	 */
	void GiveItems(UPrimalInventoryComponent* inventory, const std::vector<ResolvedItem>& items);

	/**
	 * \brief A console command of a shop or sell entry, already formatted for the player
	 */
	struct ShopCommand
	{
		FString command;
		bool exec_as_admin = false;
		FString expected_output;
	};

	/**
	 * \brief Formats the "Command" of each entry in the list under key ({steamid}, {playerid}, {tribeid}).
	 *
	 * Call before taking anything from the player. Returns false if an entry can't be read or a command
	 * can't be formatted; the reason is logged and the player gets ConfigError.
	 */
	bool BuildCommands(AShooterPlayerController* player_controller, uint64 steam_id, const nlohmann::json& entry,
		const char* key, std::vector<ShopCommand>& out);

	/**
	 * \brief Runs commands made by BuildCommands as the player, as admin for those with ExecuteAsAdmin
	 */
	bool RunCommands(AShooterPlayerController* player_controller, std::vector<ShopCommand>& commands, bool verify = false);
	bool IsStoreEnabled(AShooterPlayerController* player_controller);
	void ToogleStore(bool enabled, const FString& reason = "");

	//Discord Functions
	inline bool discord_enabled;
	inline std::string discord_sender_name;
	inline FString discord_webhook_url;
	void PostToDiscord(const std::wstring log);
} // namespace ArkShop