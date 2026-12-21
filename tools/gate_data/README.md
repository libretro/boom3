# Running the renderer gates on retail data

AGENTS.md's renderer gate is written around the free demo (`demo00.pk4`),
which boots into a map by itself. Retail `base/` data stops at the main
menu instead, so a host run against it never reaches an in-game frame and
the allocation and file-read census the gate turns on (`allocs=0 reads=0`)
is trivially zero — it passes without testing anything.

To make the gate real on retail data, put an `autoexec.cfg` next to the
paks, in the `base/` the content is in:

```
seta com_skipIntroVideo "1"
wait 120
map game/alphalabs1
```

`wait` matters: `map` is a game command, registered when the game
initializes, which is after `autoexec.cfg` is executed. Without the wait
the engine answers `Unknown command 'map'` and sits in the menu. 120
frames is comfortably past initialization and still well inside a
1500-frame run.

The map itself is a choice, not a constant: any map in the data works, and
a comparison only has to use the same one on both sides. `game/alphalabs1`
is a reasonable default — it loads quickly, has lit interiors, shadow
casters, a GUI surface and particle effects, so it exercises most of the
passes a renderer has.

The run is then the gate as AGENTS.md writes it:

    tools/egl_host/egl_host neo/boom3_libretro.so <path>/base/pak000.pk4 1500 \
        from=0 allocs=0 reads=0 doom_renderer=arb2 doom_color_format=24bit-tonemapped

Delete `autoexec.cfg`, the engine's written config and the save directory
between runs that are being compared, for the reason `determinism.sh`
already gives: a leftover shifts the frame a map load lands on.
`determinism.sh` wipes the config and the save directory but not an
`autoexec.cfg` you added, which is deliberate — it has to survive both
runs for either of them to reach a map.
