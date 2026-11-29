#ifdef PERMISSIONS_ARK
#include "../Public/ArkPermissions.h"
#else
#include "../Public/AtlasPermissions.h"
#endif

#include "Main.h"

struct PermissionCallback
{
	PermissionCallback(FString command, bool onlyCheckOnline, bool cacheBySteamId, bool cacheByTribe, std::function<TArray<FString>(uint64*, int*)> callback)
		: command(std::move(command)),
		cacheBySteamId(std::move(cacheBySteamId)),
		cacheByTribe(std::move(cacheByTribe)),
		onlyCheckOnline(std::move(onlyCheckOnline)),
		callback(std::move(callback))
	{
	}

	FString command;
	bool cacheBySteamId, cacheByTribe, onlyCheckOnline;
	std::function<TArray<FString>(uint64*, int*)> callback;
};

namespace Permissions
{
	std::vector<std::shared_ptr<PermissionCallback>> playerPermissionCallbacks;
	void AddPlayerPermissionCallback(FString CallbackName, bool onlyCheckOnline, bool cacheBySteamId, bool cacheByTribe, const std::function<TArray<FString>(uint64*, int*)>& callback) {
		playerPermissionCallbacks.push_back(std::make_shared<PermissionCallback>(CallbackName, onlyCheckOnline, cacheBySteamId, cacheByTribe, callback));
	}
	void RemovePlayerPermissionCallback(FString CallbackName) {
		auto iter = std::find_if(playerPermissionCallbacks.begin(), playerPermissionCallbacks.end(),
			[&CallbackName](const std::shared_ptr<PermissionCallback>& data) -> bool {return data->command == CallbackName; });

		if (iter != playerPermissionCallbacks.end())
		{
			playerPermissionCallbacks.erase(std::remove(playerPermissionCallbacks.begin(), playerPermissionCallbacks.end(), *iter), playerPermissionCallbacks.end());
		}
	}
	TArray<FString> GetCallbackGroups(uint64 steamId, int tribeId, bool isOnline) {
		TArray<FString> groups;
		for (const auto& permissionCallback : playerPermissionCallbacks)
		{
			// onlyCheckOnline means "only ask this callback about online players", not "never ask it".
			if (permissionCallback->onlyCheckOnline && !isOnline)
				continue;

			// Each callback has its own cache entry, so one callback's cached result can't stand in for another's.
			TArray<FString> callbackGroups;
			bool cached = false;
			if (permissionCallback->cacheBySteamId)
				cached = database->GetCachedPlayerCallbackGroups(steamId, permissionCallback->command, callbackGroups);
			if (!cached && permissionCallback->cacheByTribe && tribeId > 0)
				cached = database->GetCachedTribeCallbackGroups(tribeId, permissionCallback->command, callbackGroups);

			if (!cached)
			{
				// The callback may fill in the tribe id (it gets a pointer), so the tribe cache uses the value after the call.
				int callbackTribeId = tribeId;
				callbackGroups = permissionCallback->callback(&steamId, &callbackTribeId);
				if (permissionCallback->cacheBySteamId)
					database->UpdatePlayerGroupCallbacks(steamId, permissionCallback->command, callbackGroups);
				if (permissionCallback->cacheByTribe && callbackTribeId > 0)
					database->UpdateTribeGroupCallbacks(callbackTribeId, permissionCallback->command, callbackGroups);
			}

			for (const auto& group : callbackGroups)
				groups.AddUnique(group);
		}
		return groups;
	}

	TArray<FString> GetPlayerGroups(uint64 steam_id)
	{
		auto world = ArkApi::GetApiUtils().GetWorld();
		TArray<FString> groups = database->GetPlayerGroups(steam_id);
		auto shooter_pc = ArkApi::GetApiUtils().FindPlayerFromSteamId(steam_id);
		int tribeId = -1;
		bool isOnline = false;
		if (shooter_pc) {
			auto tribeData = GetTribeData(shooter_pc);
			isOnline = true;
			if (tribeData) {
				tribeId = tribeData->TribeIDField();
				auto tribeGroups = GetTribeGroups(tribeId);
				for (auto tribeGroup : tribeGroups)
				{
					if (!groups.Contains(tribeGroup)) 
					{
						groups.Add(tribeGroup);
					}
				}
				auto defaultTribeGroups = GetTribeDefaultGroups(tribeData);
				for (auto tribeGroup : defaultTribeGroups) 
				{
					if (!groups.Contains(tribeGroup)) 
					{
						groups.Add(tribeGroup);
					}
				}
			}
		}
		auto callbackGroups = GetCallbackGroups(steam_id, tribeId, isOnline);
		for (auto group : callbackGroups)
		{
			if (!groups.Contains(group))
				groups.Add(group);
		}
		return groups;
	}

	TArray<FString> GetTribeGroups(int tribeId)
	{
		return database->GetTribeGroups(tribeId);
	}

	TArray<FString> GetGroupPermissions(const FString& group)
	{
		if (group.IsEmpty())
			return {};
		return database->GetGroupPermissions(group);
	}

	TArray<FString> GetAllGroups()
	{
		return database->GetAllGroups();
	}

	TArray<uint64> GetGroupMembers(const FString& group)
	{
		return database->GetGroupMembers(group);
	}

	bool IsPlayerInGroup(uint64 steam_id, const FString& group)
	{
		TArray<FString> groups = GetPlayerGroups(steam_id);

		for (const auto& current_group : groups)
		{
			if (current_group == group)
				return true;
		}

		return false;
	}

	bool IsTribeInGroup(int tribeId, const FString& group)
	{
		TArray<FString> groups = GetTribeGroups(tribeId);

		for (const auto& current_group : groups)
		{
			if (current_group == group)
				return true;
		}

		return false;
	}

	std::optional<std::string> AddPlayerToGroup(uint64 steam_id, const FString& group)
	{
		return database->AddPlayerToGroup(steam_id, group);
	}

	std::optional<std::string> RemovePlayerFromGroup(uint64 steam_id, const FString& group)
	{
		return database->RemovePlayerFromGroup(steam_id, group);
	}

	std::optional<std::string> AddPlayerToTimedGroup(uint64 steam_id, const FString& group, int secs, int delaySecs)
	{
		return database->AddPlayerToTimedGroup(steam_id, group, secs, delaySecs);
	}

	std::optional<std::string> RemovePlayerFromTimedGroup(uint64 steam_id, const FString& group)
	{
		return database->RemovePlayerFromTimedGroup(steam_id, group);
	}

	std::optional<std::string> AddTribeToGroup(int tribeId, const FString& group)
	{
		return database->AddTribeToGroup(tribeId, group);
	}

	std::optional<std::string> RemoveTribeFromGroup(int tribeId, const FString& group)
	{
		return database->RemoveTribeFromGroup(tribeId, group);
	}

	std::optional<std::string> AddTribeToTimedGroup(int tribeId, const FString& group, int secs, int delaySecs)
	{
		return database->AddTribeToTimedGroup(tribeId, group, secs, delaySecs);
	}

	std::optional<std::string> RemoveTribeFromTimedGroup(int tribeId, const FString& group)
	{
		return database->RemoveTribeFromTimedGroup(tribeId, group);
	}

	std::optional<std::string> AddGroup(const FString& group)
	{
		return database->AddGroup(group);
	}

	std::optional<std::string> RemoveGroup(const FString& group)
	{
		return database->RemoveGroup(group);
	}

	bool IsGroupHasPermission(const FString& group, const FString& permission)
	{
		// GetGroupPermissions returns nothing for a group that doesn't exist.
		return GetGroupPermissions(group).Contains(permission);
	}

	// Reads and parses each group's permission list once, checking for the permission and "*" together.
	static bool AnyGroupHasPermission(const TArray<FString>& groups, const FString& permission)
	{
		for (const auto& current_group : groups)
		{
			const TArray<FString> permissions = GetGroupPermissions(current_group);
			if (permissions.Contains(permission) || permissions.Contains(L"*"))
				return true;
		}

		return false;
	}

	bool IsPlayerHasPermission(uint64 steam_id, const FString& permission)
	{
		return AnyGroupHasPermission(GetPlayerGroups(steam_id), permission);
	}

	bool IsTribeHasPermission(int tribeId, const FString& permission)
	{
		return AnyGroupHasPermission(GetTribeGroups(tribeId), permission);
	}

	std::optional<std::string> GroupGrantPermission(const FString& group, const FString& permission)
	{
		return database->GroupGrantPermission(group, permission);
	}

	std::optional<std::string> GroupRevokePermission(const FString& group, const FString& permission)
	{
		return database->GroupRevokePermission(group, permission);
	}
}