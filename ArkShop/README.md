# ASE ArkShop

## Upgrading SQLite databases

ArkShop checks the unique Steam ID index before it registers shop commands. If duplicate player records are identical, it backs up the database and removes the extra rows in the same transaction that creates the index. The backup includes committed WAL data.

If duplicate records have different points, kits, or total spent, startup stops and logs the backup path. Use the backup to reconcile the conflicting records before restarting ArkShop. Keep all records until you have determined which values belong to each player.

## Sale rewards that run commands

Each command on a sell entry needs an `ExpectedOutput` value. Use the exact console response that the command returns only after it delivers the reward. ArkShop checks that response before reporting a successful sale. A command that cannot confirm delivery needs an explicit confirmation from its implementation before it can be used as a sale reward.

A command can produce game effects before returning or throwing. If a later step fails, ArkShop attempts to return the sold items and remove item rewards it added. Commands should tolerate repeated attempts where a prior attempt may already have applied its effects.
