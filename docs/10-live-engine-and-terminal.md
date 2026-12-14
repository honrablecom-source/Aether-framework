# 10 - The live engine, and the terminal that talks to it

The first nine documents describe a design and a set of negative results. This one is the other
half: the configuration that actually executes Luau inside a 2026 client, and the front-end work
that followed once execution existed. Everything below was run; the checks that produced each claim
are named next to it.

## The engine that runs

`AetherModule.dll` — the module this repo built — does not survive in the client. It is loaded, it
executes, and the client then terminates on a module-presence check. That is a measured result, and
it is why the shipped build is not the one in `src/module/`.

What runs instead is a second engine, built from a public DiHH-lineage source tree, shipped as
`Module.dll` inside the **patched client copy** (doc 08). Two properties matter:

| property | value | how it was checked |
|---|---|---|
| engine image | `Module.dll`, 5.4 MB, built `Release x64` | loaded address in the client's module list |
| protocol | `127.0.0.1:6969`, 32-byte hex token in `%LOCALAPPDATA%\Orion\port.token`, `uint32` big-endian length prefix, UTF-8 body | a script sent by a socket client appears in `Logs.log` |
| output channel | `print` / `warn` hooks write `Logs.log`; nothing returns over the socket | `print("x")` from the client, then read the tail of the log |
| execution identity | `getthreadidentity()` returns `8` inside the executor thread and inside a `task.spawn` child | direct probe |

The one-click path is: launch the patched client → wait for the listening port → connect → send. On
this machine that is ~12 s from click to the engine's own `Module are working` line.

The engine's built-in updater is permanently disabled. It replaced `Module.dll` with a build whose
offsets did not match the pinned client and the engine went silent; the update path is now
harvest → regenerate the offset atlas → rebuild, run by hand.

## The print hook, and why it broke identity checks

Hooking `print` by rebinding the global was the obvious implementation and it is wrong. The global
environment then holds a Lua closure where the original C function used to be, so every identity
check that looks at `print` fails — and those checks are a large part of any conformance suite.

Patching the closure in place fixes it: take `CClosure->c.f` for the original `print`, store it,
and write the hook function pointer into the same slot. The closure object, its type, and its
address do not change; only the function it dispatches to does.

Verified with a probe run through the engine:

```
print(iscclosure(print), islclosure(print), isexecutorclosure(print))
  -> true  false  false
```

and the same three values inside `task.spawn`, `task.defer`, `pcall`, and through
`getfenv(0).print` — all four see the identical closure. A `loadstring` chunk sees the same one.

Output is filtered by thread identity on the way in: only lines from identity ≥ 8 reach the log.
Without that, a busy game buries the user's output under the client's own chatter, which is what
made the terminal look like it was echoing the engine instead of the script.

## `debug.getstack` and the C-function frame

The conformance suite calls `debug.getstack(1, 1)` from inside a function that computed `"a" .. "b"`
and expects `"ab"`. The first implementation walked back from the current `CallInfo` and
decremented before counting, which skipped the caller: on this Luau build a C function does not get
a `CallInfo` of its own, so the current frame **is** the caller. The fix is to count from the current
frame, not one below it:

```cpp
int seen = 0;
for (CallInfo* ci = target->ci; ci > target->base_ci; --ci)
{
    if (is_internal_stack_frame(ci)) continue;
    if (++seen == level) return ci;
}
```

Slots are then `ci->base + index` with `index` 1-based for the scalar form. Before the fix,
`debug.getstack(1, 1)` returned the `pcall` closure rather than the string; after it, the value at
slot 1 is the string the frame computed.

## Conformance, stated honestly

Two suites were run against the engine, and the numbers are different because the suites are.

| suite | result | note |
|---|---|---|
| Older UNC-style suite | 78/83 (94%) | environmental failures: the runner wants its own place |
| Vyperia UNC | 125/132 scored (94.7%), 168 listed, 36 untested | run inside its own harness, which auto-executes on inject |

The residual failures are behavioural, not missing: `Regex.new` does not return the full match the
suite expects, and a handful of checks need server-side state (network ownership, replication)
that a client-only fixture cannot fabricate. sUNC v2 still refuses to run outside its own game, so
there is no sUNC number to quote — a score would require joining that place, and the client's
`TeleportService:Teleport` returns success and does nothing on this build.

## The terminal

The front end is a WPF shell with a Monaco editor in a WebView2. Its terminal was a `ListBox` of
`TextBlock`s: selection was per row, no partial text could be grabbed, and the only way to extract
a fragment of an error was to retype it.

It is now a read-only `RichTextBox` subclass — a console surface rather than a list of rows:

- drag selects across any number of lines, partial lines included; `Ctrl+C` copies exactly the
  selection. Verified by dragging across three lines and reading the clipboard back: 95 characters,
  starting mid-line on the first and ending mid-line on the third.
- a copy-all button (`Ctrl+Shift+C`, right-click menu) puts the whole scrollback on the clipboard
  with its timestamps. When a search or level filter is active, the filtered set is what is copied:
  re-adding lines the operator just filtered out is the surprise, not the convenience.
- lines are appended incrementally and the document is rebuilt only on terminal switch, filter
  change or theme change — a rebuild is also what re-resolves the level colours after a theme swap.
- scrollback is capped at 4000 paragraphs and trimmed from the top. Every paragraph is a live
  `FlowDocument` element, not a virtualised row, so the ceiling has to stay low.
- autoscroll follows new lines only while the view is already at the bottom.

The lesson worth keeping: a `FlowDocument` is not in the control's visual tree, so it does not
inherit `FontFamily` or `FontSize`. Feed them explicitly or every line renders at the default font.

## Run, and the three separate reasons it needed two presses

"Press Run twice" was three defects that all presented the same way.

| cause | what it did | fix |
|---|---|---|
| last-editor handle was only set on activation | restored tabs are created without activation, so after any restart the handle was null and `Run` opened a blank tab instead of running | register every editor tab when it is created |
| the Monaco read had no timeout | the WebView answers off-thread; a wedged renderer left the `await` pending forever and the press did nothing at all | cap the round-trip at 1.5 s and fall back to the tab's last known text |
| sessions were matched to instances by object reference | a reconnect produces a fresh instance object for the same engine, so every message raised against the old handle was dropped silently | match on `Instance.Id` |

Also: every failure path now says what happened, in the terminal, instead of returning quietly. A
silent guard is indistinguishable from a broken button — which is exactly how all three of these
were first read.

Verified end to end in the shipping build: fresh launch, Home tab active, **one** press of Run
after selecting a script tab → the script's `writefile` oracle appeared on disk and its `print`
appeared in the terminal.

## Inject lag, and a poll that cost a third of a core

After injection the client held ~30% of one core while sitting idle in a baseplate. The offender was
not the hook set: it was a `Sleep(10)` loop polling the `DataModel` in game memory, walking the job
list on every tick. It is now 75 ms. A teleport is caught by the step hook; that loop only notices
the DataModel changing or the game being left, and neither needs 10 ms resolution.
