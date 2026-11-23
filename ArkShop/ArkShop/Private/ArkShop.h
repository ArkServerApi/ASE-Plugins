#pragma once

#include "Database/IDatabase.h"

#include "json.hpp"

#include <functional>

namespace ArkShop
{
	inline nlohmann::json config;
	inline std::unique_ptr<IDatabase> database;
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
	bool IsStoreEnabled(AShooterPlayerController* player_controller);
	void ToogleStore(bool enabled, const FString& reason = "");

	//Discord Functions
	inline bool discord_enabled;
	inline std::string discord_sender_name;
	inline FString discord_webhook_url;
	void PostToDiscord(const std::wstring log);
} // namespace ArkShop