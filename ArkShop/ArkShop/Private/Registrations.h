#pragma once

#include <exception>
#include <functional>
#include <stdexcept>
#include <vector>

#include <API/Ark/Ark.h>

namespace ArkShop::Registrations
{
	inline std::vector<std::function<void()>> cleanup;

	template <auto Add, auto Remove, typename Callback>
	void Command(const FString& name, Callback callback)
	{
		cleanup.emplace_back([name] { (ArkApi::GetCommands().*Remove)(name); });
		try
		{
			(ArkApi::GetCommands().*Add)(name, callback);
		}
		catch (...)
		{
			cleanup.pop_back();
			throw;
		}
	}

	template <typename Callback>
	void Chat(const FString& name, Callback callback)
	{
		Command<&ArkApi::ICommands::AddChatCommand, &ArkApi::ICommands::RemoveChatCommand>(name, callback);
	}

	template <typename Callback>
	void Console(const FString& name, Callback callback)
	{
		Command<&ArkApi::ICommands::AddConsoleCommand, &ArkApi::ICommands::RemoveConsoleCommand>(name, callback);
	}

	template <typename Callback>
	void Rcon(const FString& name, Callback callback)
	{
		Command<&ArkApi::ICommands::AddRconCommand, &ArkApi::ICommands::RemoveRconCommand>(name, callback);
	}

	template <typename Callback>
	void Timer(const FString& name, Callback callback)
	{
		Command<&ArkApi::ICommands::AddOnTimerCallback, &ArkApi::ICommands::RemoveOnTimerCallback>(name, callback);
	}

	template <typename T>
	void Hook(const std::string& name, LPVOID detour, T** original)
	{
		cleanup.emplace_back([name, detour]
		{
			if (!ArkApi::GetHooks().DisableHook(name, detour))
				Log::GetLog()->error("ArkShop couldn't remove hook {}", name);
		});
		try
		{
			if (!ArkApi::GetHooks().SetHook(name, detour, original))
				throw std::runtime_error("couldn't install hook " + name);
		}
		catch (...)
		{
			cleanup.pop_back();
			throw;
		}
	}

	inline void Clear()
	{
		while (!cleanup.empty())
		{
			auto remove = std::move(cleanup.back());
			cleanup.pop_back();
			try
			{
				remove();
			}
			catch (const std::exception& error)
			{
				Log::GetLog()->error("ArkShop couldn't undo a registration: {}", error.what());
			}
			catch (...)
			{
				Log::GetLog()->error("ArkShop couldn't undo a registration: unknown error");
			}
		}
	}
}
