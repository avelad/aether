# Versions of the API

The API has a version of its own, apart from Aether's: **2.0**.

| Change | Means |
| --- | --- |
| 2.0 → 2.1 | There are new functions or capabilities. Apps for 2.0 go on working |
| 2.x → 3.0 | Something was removed or changed. Apps have to be built again |

A device opens an app when the first number is its own and the second is not newer.
Otherwise it says which Aether the app needs.

## Which one to put in the manifest

The oldest that has everything the app calls, so that it opens on more devices. The
build checks it, and names any function that is newer.
[All functions](api.md) says since when each one exists.

## In this repository

The list of what an app may call is [api_symbols.csv](../../sdk/api_symbols.csv). A
change to it follows these rules, and the project checks them on every pull request:

- A new function carries the next minor version. Those that come after it share that version until it is released.
- Removing one, or changing what it takes, starts a new major version, and the same pull request brings every app of `apps/` up to it.
- What can be written with the rest of the API goes in a library of the SDK, `sdk/lib/`, and not in the system.
