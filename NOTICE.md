# Scope and provenance

## What is in here

- **Original work:** `src/` (main, app, ui, inject, executor, offsets), `src/module/` entry points,
  `src/proxy/`, `probes/`, `tools/`, and every file in `docs/`.
- **Measured results:** the injection matrix in `docs/03-hyperion.md` and the ledger in
  `docs/07-what-worked.md`. Every row was executed against a real client on one machine. The two
  logs in `evidence/logs/` are raw output from that machine, unedited apart from path scrubbing.

## What is deliberately not in here

- **The Luau VM, mbedTLS, Zstd, and the 345-file environment layer of the module.** The module
  builds against third-party sources whose licences are not mine to redistribute. `src/module/`
  ships the entry points, which is the part that carries the technique; the rest is a rebuild the
  reader has to do with their own copies.
- **A patcher for the client.** `docs/08-patched-client.md` describes the route from first
  principles and gives no automated tooling, because a one-click client patcher is a different
  artifact with a different audience.
- **Any offset claimed as verified.** The seeded values target a different client build and are
  marked `unverified` in `offsets.json`. See `docs/04-offsets.md`.

## On the proxy

`src/proxy/` is a **negative result**, kept because it is evidence. It ships with a deploy script
and a revert script, and the revert script is the important one. Installing it breaks the client
until the stock `WebView2Loader.dll` is put back. Do not ship it, do not bundle it with a launcher.

## On the paths

Scripts default to `C:\Aether` as the project root. That is a neutral placeholder — change it to
wherever you put the tree. No author-machine paths are used anywhere in this repository.

## On use

The techniques here are published research on a system's own defences: how they work, how they are
measured, and where each bypass attempt terminates. Against a live account, injecting into the
client violates the platform's terms of service and is enforced. That is a statement about
consequences, not a warning label; the reader is an adult who can price it.
