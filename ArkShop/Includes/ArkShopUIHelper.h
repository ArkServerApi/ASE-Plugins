#pragma once

#include <API/ARK/Ark.h>

// Own macro: redefining the server API's export macro here would change every API header included after this one.
#ifdef ARKSHOPUI_EXPORTS
#define ARKSHOPUI_API __declspec(dllexport)
#else
#define ARKSHOPUI_API
#endif

namespace ArkShopUI
{
	inline ARKSHOPUI_API bool RequestUI(AShooterPlayerController* player_controller)
	{
		using T = bool (*) (AShooterPlayerController*);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "RequestUI")));

		// An ArkShopUI build without this export used to crash the server here
		if (!addr)
			return false;

		return addr(player_controller);
	}

	inline ARKSHOPUI_API bool Reload()
	{
		using T = bool (*) ();

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "Reload")));

		// An ArkShopUI build without this export used to crash the server here
		if (!addr)
			return false;

		return addr();
	}

	inline ARKSHOPUI_API bool UpdatePoints(uint64 steam_id, int points)
	{
		using T = bool (*) (uint64, int);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "UpdatePoints")));

		// An ArkShopUI build without this export used to crash the server here
		if (!addr)
			return false;

		return addr(steam_id, points);
	}

	inline ARKSHOPUI_API bool PlayerKits(uint64 steam_id, FString kitdata)
	{
		using T = bool (*) (uint64, FString);

		HMODULE hmodule = GetModuleHandleA("ArkShopUI.dll");
		if (!hmodule)
			return false;

		T addr = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(hmodule, "PlayerKits")));

		// An ArkShopUI build without this export used to crash the server here
		if (!addr)
			return false;

		return addr(steam_id, kitdata);
	}
}