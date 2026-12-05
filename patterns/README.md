# Gathering patterns

Each Lua file defines one editable pattern. The app installs these defaults into
its writable pattern folder, updating unedited defaults while preserving custom
files. Open that folder
from **Game → Patterns**, edit or add a file, then reload while stopped. Source is
captured for each launch, so edits do not change an active run.

`configure(settings)` receives `width`, `scale` (percent), `repetitions`,
`invert-fb`, `invert-lr`, and `facing` (0–7). Scripts choose how to use these values.
`configure` initializes movement and returns an empty table. It does not supply
speed or run limits. The Natro-derived patterns use scale/repetitions; Square, Rows and Cross also
use width. Facing is already applied by Gathering before execution.

Rows is Aurex's row-by-row zigzag, stored in `Lines.lua` for compatibility with
edited installations. Natro Lines uses long passes and one-tile sideways steps;
Slimline is a narrow side-to-side sweep. These are different movement patterns.

`next(view)` returns one movement or key operation. `camera` operations accept
`rotate-left`, `rotate-right`, `pitch-up` or `pitch-down` and a `steps` count.
They use taps with one settling interval by default. Optional `input = 'tapped'`
sends the requested taps without that interval; the pattern supplies its settling pause.
Kettle alone opts into this mode, retaining its 35 ms turn and 45 ms tilt pauses.
Balance pitch changes within a cycle; the host also restores outstanding pitch
when a timed, bag, objective or priority interrupt ends gathering. `cycle_end` marks a safe point
for optional correction. The host controls real movement speed, input release,
backpack/time limits, interrupts, return and recovery. A script does not need to
implement them. The files use the same sandbox as custom Lua patterns.

A `walk` can include `settle_ms` (0–250 whole milliseconds, default 0) to stop
movement briefly after the leg while keeping the gathering tool held. This runs
within the same input job, avoiding a separate pattern-step handoff. Kettle uses
it for the original AHK's 20 ms between walks; other patterns keep their authored timings.

The twelve Natro-derived files are attributed in `licenses/Natro-ports.txt`.

Kettle is a conversion of Dully176’s supplied AHK pattern (version 0.1.0). It keeps
the two-pass Pine route, wall offsets, diagonal moves and camera turns, with the
original digital-token stops disabled. Use 100% scale and 1 repetition for the
original geometry. Its recommended field settings are listed in `Kettle.lua`;
selecting a pattern does not overwrite your field settings.

## Dully Setup v3

These patterns by Dully176 are bundled under the names used by the setup's field
settings. The table shows the intended assignments.

| Setup | Pine Tree | Blue Flower | Bamboo |
| --- | --- | --- | --- |
| Main | `Kettle` | `DullyBFFv4` | `DullyBambv4` |
| Tad Alt 1 | `Straw` | `bffalt1-ver2` | `bambalt1-v2` |
| Tad Alt 2 | `Alt2` | `bffalt2` | `BambooSkirt` |

The new ports keep the authored sweep counts, wall alignment moves and pauses.
`Straw` uses the repetition setting. `BambooSkirt` uses scale and direction
inversion. The other new patterns use fixed distances and loop counts.

Use the field's **Paste** control with the JSON line for that
field. Aurex's gather timer accepts up to 120 minutes. Change `UntilMins` from
9999 to your preferred value within that limit before importing an alt's
settings. The setup sheet lists Center for Kettle, while the original Kettle
file specifies Upper Left at distance 7. The routes put the character in different
starting positions, so test the setup with the route you actually use.

The ZIP's travel and walk-back paths are separate from the gathering patterns.
Dully describes the main paths as optional and the alt arrival paths as required.
The alt setups need matching landing spots and camera pitch before gathering.
Aurex uses its standard travel routes with these patterns.
