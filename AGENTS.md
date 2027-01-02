# AGENTS.md

Instructions for anyone, human or agent, changing this core. Read the
section that covers the code you touch before touching it. Where a rule
has a check, the check runs before delivery and its result goes in the
delivery summary, not in the commit message.

## The core never blocks

`retro_run` returns when the frame is done, and nothing in it waits.

- **No sleeping, spinning or joining on a frame path.** No `Sys_Sleep`,
  busy-wait, `sthread_join`, `vkDeviceWaitIdle`, `glFinish`, fence wait
  with a timeout, or `glClientWaitSync` that waits. A GPU fence is polled
  with a zero timeout and the frame goes on without the result.
- **No locks.** Threads talk through atomics, SPSC rings
  (`retro_spsc`) and eventcount park/wake (`retro_eventcount`). The
  file system's background reader is one model: the main thread hands
  it requests and takes results without waiting, and a read it gives
  up on is cancelled, not waited for. The Vulkan render thread is the
  other: it owns the backend from the submit to the join, and the two
  threads never share a table while both run. Each side has its own
  upload queue, staging arena, grave list and deferred frees
  (`enum vkb_side`, vk_internal.h); the main side's move to the render
  side at `vkb_frame_handoff`, the render side's frees drain at the
  join, image slots and memory blocks are picked from opposite ends of
  their tables, and what the render thread allocates in its frame is a
  dedicated block. A side touching the other's is counted
  (`vkb_owner_violations`), reported at unload and gated by `vk_host`.
  The Linux workflow fails on any `slock_`/`scond_` in the core's own
  threading.
- **The main thread is joined only at teardown**, and the reader reads
  in chunks so that join is bounded (`bgread_read`). The render thread's
  frame is waited for at the end of `retro_run` (`vkt_join`, an
  eventcount park) because the frontend takes the finished image there;
  that wait, and `vkb_acquire_slot`'s fence wait on a frame three
  behind, are the two waits the Vulkan path still has, and the shape
  that removes them is presenting the previous frame's image when the
  current one is not done. That is a latency decision, made deliberately
  or not at all.
- **Everything threaded is behind `HAVE_THREADS`**, and the
  `HAVE_THREADS=0` build links with no thread symbol in it (the Linux
  workflow checks).
- **No driver round trips on the frame path.** `glGetError`,
  `glGet*`, `glReadPixels`, `vkGetQueryPoolResults` with a wait: at init,
  at a load, or in a developer command, never per frame. Whether a
  driver takes a blit or a format is a property of the objects, probed
  once when they are made. A read back the game asks for in play (the
  objective screenshots, `CaptureRenderToFile`) is a render command,
  `RC_CAPTURE_RENDER`: the back end copies the rectangle into a buffer
  the GPU fills (a pixel pack buffer behind a fence on GL, the frame's
  capture buffer on Vulkan) and the main thread takes the pixels when
  the frame is done - `RB_CapturesPoll` with a zero timeout,
  `vkb_captures_deliver` when the slot comes back - never waits for
  them, and the file goes out through `WriteFileInBackground` on the
  reader's thread, which also closes the bytes' ownership: the buffer is
  the file system's once handed over. `tools/egl_host/capture_check.sh`
  checks the shots come out of every renderer, lit and alike.

## Nothing compiles on the draw path

After the backend is up, no pipeline, shader module or GL program is
created at a draw, on any thread, inside `retro_run`, or on a load
screen's frames. This covers the Vulkan graphics pipelines, the GL
programs and their binaries, and anything a renderer adds later. A code
path that creates one at its first use is a bug, even when it runs once
per state and even on the first frame after a level load: that frame is
the one the player watches.

- **Every draw has its pipeline ready.** The Vulkan backend's
  pipelines are warmed ahead of the draw: the passes whose state is
  fixed (depth fill, shadows, interactions, fog, blend lights, the low
  resolution particle pass, the composite) when the backend comes up and
  when the scene format changes (`RB_VK_WarmPipelines`), a material's
  stages when the material is parsed (`RB_VK_WarmMaterial`, from
  `idMaterial::Parse`), and the display transform's post passes and
  composite, whose targets follow the colour format options, at the
  same times and at every option change (`hdr_vk_warm`, through
  `GLimp_WarmPrograms`). The default gate run never draws them, which
  is why `hdr_check.sh` runs every colour format through the host.
- **Every GL program is built at `R_InitOpenGL`, at a material's parse,
  or at the option change that needs it.** `R_InitOpenGL` links the
  renderer's programs, the half resolution particle pass's
  (`RB_LowResPrograms`) and the present's (`GLimp_WarmPrograms`: the
  display transform, the 24-bit present, the VR layer, for the options
  as they stand); `update_variables` calls `GLimp_WarmPrograms` again
  after an option change, so a composite that bakes an option in is
  rebuilt there and not at the next frame. A `*_ready()` function that
  builds on first use is the miss path, kept so a draw still renders;
  every build goes through `R_ProgramBuilt`, which counts one outside
  those windows as made on the draw path, reported at unload as
  "boom3: gl programs %u, made on the draw path %u". `tools/egl_host`
  exits 3 unless it is 0.
- **One place derives the key.** A warm fills a `vkb_draw_t` the way
  the pass fills it and hands it to `vkb_warm`; the draw hands the same
  struct to `vkb_draw`; both go through `vkb_draw_key`. A new field on
  the key, a new pass, or a new program means a new warm, in the same
  change, or the gate below fails.
- **The key holds only what the pipeline reads.** `vkb_pipeline_key_normalize`
  masks the state bits to the ones the pipeline consumes and clears an
  axis the pipeline does not read (a mirror view with the stencil off).
  State the shader reads from its block (the alpha test) is not in the
  key. Before a field moves from the key to a uniform or to dynamic
  state, show the dynamic version renders the same.
- **A miss still renders, and is counted.** `vkb_pipeline` makes a
  pipeline it was not warmed for, so the draw is never skipped or
  approximated, and counts it: `vkb_pipeline_misses`. The core reports
  the count at unload and `tools/vk_host` exits 3 unless it is 0; the
  GL renderers' count is `r_programMisses`, gated by `tools/egl_host`
  the same way.
- **No shader cache as the fix.** A disk cache is for a low-end
  machine's load time. It never removes a stutter: the invariants above
  hold with no cache at all, and a first run with none plays the same as
  a run with a warm one.

### The gate

Any change under `neo/renderer/`, to the GL present or display
transform in `neo/sys/libretro/libretro.cpp`, or to how materials are
parsed runs, by hand before delivery, on the free demo (`demo00.pk4`,
see README) on lavapipe and llvmpipe:

    make -C tools/vk_host && make -C tools/egl_host
    VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
      tools/vk_host/vk_host neo/boom3_libretro.so <path>/demo00.pk4 1500 from=0 allocs=0 reads=0
    tools/egl_host/egl_host neo/boom3_libretro.so <path>/demo00.pk4 1500 from=0 allocs=0 reads=0 \
      doom_renderer=arb2 doom_color_format=24bit-tonemapped

- each host exits 0: zero pipelines or programs made on the draw path,
  zero renderer allocations and zero file bytes read on the main thread
  over the in-game frames
  (`tools/egl_host/hdr_check.sh` runs every GL renderer through every
  display transform and fails on a host that exits otherwise;
  `tools/egl_host/capture_check.sh` runs the objective screenshots on
  every renderer and fails on a black or a different one);
- the per-frame hashes it prints equal the parent commit's, run the
  same way (a picture change needs its own reason, stated);
- the pipeline count it prints is reported, and does not grow without
  a reason;
- two runs of the build hash alike, on both renderers:

      tools/egl_host/determinism.sh tools/vk_host/vk_host neo/boom3_libretro.so <path>/demo00.pk4 600
      tools/egl_host/determinism.sh tools/egl_host/egl_host neo/boom3_libretro.so <path>/demo00.pk4 600

  (the Vulkan line wants `VK_ICD_FILENAMES` as above). The script wipes
  the state between runs and exits 3 on a frame that differs.

A run that compares two builds starts both from the same state: the
engine writes its config, keys and the objective screenshots into the
save directory, and a leftover from the previous run shifts the frame a
map load lands on. Delete it before each run; `determinism.sh` does. (A
core from before the save directory was used writes a `base/` beside the
content's directory, which every core reads: that one goes too.)

What the game writes goes to the directory of the loaded game's name in
the save directory (`Sys_GetPath(PATH_SAVE)`, `gameFolder`), never to the
install, which may be read-only. What is read is looked for there first
and in the install after it.

A game that is loaded after another in the same copy of the core draws the
same frames as in a copy of its own: `then=<content>` to `vk_host` or one of
the Direct3D hosts loads
and runs it after the first was unloaded. The engine's memory goes with a
game (`Mem_Shutdown`), so nothing static may keep a pointer into it, a
`idStr` or list with something in it included, and a static that says "done
once" is reset where its subsystem shuts down.

The renderer can be another for each of them.  `tools/renderer_switch` has
the hosts take turns on one loaded copy of the core, and holds every frame
and its share of the sound against the same game in a process of its own.
Mix Doom 3 with Quake 4 in it, and have Quake 4 come twice:

    sh tools/renderer_switch/check.sh neo/boom3_libretro.so 420 \
        arb2:<path>/demo00.pk4 vulkan:<path>/q4base/pak001.pk4 \
        arb2:<path>/q4base/pak001.pk4 vulkan:<path>/demo00.pk4

## The process is the frontend's

Nothing here calls `exit()` or `abort()`. `common->FatalError` and
`Sys_Error` throw an `idFatalException`, which no engine code catches; the
libretro calls do (`game_fail`), tell why, and ask to be unloaded. The
engine is shut down in `retro_unload_game` and not before, as what is on the
stack still uses it. On the render thread it is kept for `RB_VK_Sync`. A new
libretro call that runs engine code has to catch it too. A game can go at any
frame, in the middle of a level load as well, and leaves nothing for the next:

    sh tools/renderer_switch/fatal.sh neo/boom3_libretro.so <path>/demo00.pk4 vulkan

`tools/egl_host/hdr_check.sh` runs the same host over every HDR
configuration and inherits the gate.

## Every frame is a function of the frame count

The same build, from the same state, with the same input draws the same
frame N on every run; that is what makes a frame hash a test. Nothing a
frame draws may come from the wall clock or from a thread's timing.

- **The tic clock is the only clock on a drawn path.** `com_frameTime`
  and `com_ticNumber` advance per `retro_run`. `Sys_Milliseconds`,
  `eventLoop->Milliseconds()` and `Core_Milliseconds` are for logs,
  profiling and the load-time report, never for a GUI's time, a
  material's `time` register (`frameShaderTime`), a pacifier's throttle
  or an animation.
- **A count a thread advances is read at the hand-over, not at the
  pump.** The reader's bytes count when the main thread takes the file
  (`ReadFile`'s prefetch hit, `CompleteBackgroundImageLoads`), not when
  the reader finishes it: what has finished by the time a frame polls
  depends on the reader's speed, and the load bar drawn from it would
  differ from run to run.
- **Nothing is drawn more than once a frame.** The phased map load draws
  the loading GUI from `Frame()`; while it runs, a loader that wants the
  bar moved sets its state (`PacifierUpdate`) and does not call
  `UpdateScreen`, which would render frames nobody sees.

## Zero-copy

Every change looks for copies to remove in the code it touches, and
every delivery says what it found. A copy that stays has a reason a
reader can see.

- **One owner, the rest borrow.** A pak entry is read in place through
  the file view (`GetFileView`), a decoder writes into the memory the
  upload will take, and a borrowed slice outlives every consumer,
  including the driver call it is passed to.
- **No slurps.** Files are mapped (`rzip`) or streamed through
  libretro-common's `filestream`; a file read whole into a fresh buffer
  to be parsed or copied on is a bug when it could be mapped.
- **No file is read on the main thread in play.** A read in a game
  frame is a disk seek, and from a deflated pak entry an inflate, on
  the frame path. What a frame needs from a file was fetched for it by
  the reader (`BackgroundDownload`, `WriteFileInBackground` for the
  other direction) and is taken where it lies: the RoQ player
  (`idCinematicLocal`) hands the whole file to the reader when the
  video is opened and decodes each frame from that buffer in place
  (`ReadBytes`), falling back to the file only while the fetch is
  pending or the reader is absent. The census counts the bytes the
  main thread reads over the in-game frames ("file bytes read" in the
  census line) and the hosts gate it with `reads=0`; the parent of the
  change read 1.36 MB in the demo's first thousand in-game frames,
  the in-game video screens re-read from the pak every other frame.
- **Nothing per frame that could be per load.** No allocation, no
  `memcpy` of a buffer the GPU could read where it is, no re-upload of
  data that did not change. Frame memory comes from `R_FrameAlloc`,
  which is 16-byte aligned on every pointer width (`tools/alignment`
  checks); a bump allocator that packs variable records rounds its
  stride (`CM_PolygonSize`).
- **Measure, then say.** Bytes copied and allocations made are work
  results and go in the delivery summary. They are not frame-time
  results until a timing shows it.

## No mid-game allocations

Once a map is up, a frame allocates nothing: no `Mem_Alloc`, `new`,
`malloc`, `idList` growth, `idStr` growth, or driver object creation on
any path `retro_run` takes while the player is in the game. Memory a
frame needs comes from `R_FrameAlloc`, from a pool or ring filled at
init or at the map load, or from an object made then and reused.

- **Size at the load, not at the first use.** A buffer whose size
  depends on the level (surfaces, lights, shadow volumes, sound
  channels, decals) is sized when the level loads and kept; one that
  can grow grows at a load screen and never from a frame. A first frame
  that grows a list is the first-use compile of the memory world and is
  a bug for the same reason.
- **Per-frame records come from a pool.** The interaction's surface
  table, the facing and cull bits a shadow volume is built from and a
  GPU shadow's record are made and freed every frame a model deforms;
  they come from `R_AllocInteractionBytes`, an `idDynamicBlockAlloc`
  beside the triangle allocators in `tr_trisurf.cpp`, which takes a base
  block from the heap at the load and hands pieces of it out after.
  Anything else shaped like that (made and freed within a frame or two,
  of a size the level decides) goes the same way, not through
  `R_StaticAlloc`; a conversion a frame needs (the Vulkan path narrowing
  a dynamic model's indexes to 16 bits, `idVertexCache::VulkanAlloc`)
  runs through a stack buffer a run at a time, not a heap buffer.
- **A varying count is a high-water mark.** A per-frame structure
  with a varying count (draw surfaces, particles, visible lights) has a
  capacity it was given at load, with a counted spill, not a
  reallocation; the block allocators' base blocks are the one growth a
  frame may cause, and it stops at the level's high-water mark.
- **Driver objects are made at init or at a load.** No GL buffer,
  texture, framebuffer or Vulkan image, buffer or descriptor set is
  created from a frame; a target that follows the window or an option is
  remade when that changes (`hdr_ensure_target`, `vkb_frame_format`),
  which is an event, not a frame.
- **The census and its gate.** Each frame that begins and ends in
  game adds the heap's allocations (`Mem_GetFrameStats`, `Mem_Alloc`
  and `Mem_Alloc16` both) and the renderer's (`R_StaticAlloc` calls) to
  a census the core reports at unload, with the bytes the main thread
  read from files (`GetReadCount`): "boom3: game frames %u, heap
  allocations %u, renderer allocations %u, file bytes read %u". The
  hosts take `allocs=<n>` and `reads=<n>` and exit 3 when the
  renderer's count or the bytes are above n; the gate runs with
  `allocs=0 reads=0`, which is what the demo's first thousand in-game
  frames read on both renderers. The heap count is reported, not gated: on
  the demo it reads about 460 on GL and 530 on Vulkan, all growth to a
  high-water mark, none of it per frame: the articulated figure physics keeps its contact
  constraints and makes a new one, with its `idVecX` and `idMatX`
  storage, each time a frame has more contacts than any before
  (`idPhysics_AF::SetupContactConstraints`, `idAFConstraint_Contact::
  ApplyFriction`), and the block allocators take base blocks as the
  level's geometry first needs them. A change that touches a frame path
  runs the gate and says what the census read; a heap count that keeps
  rising frame after frame, rather than settling, is a leak or a
  per-frame allocation and is fixed before delivery.

## Every frame is another one

Above 60 fps the frames in between two tics are drawn a part of the way to
the last one (`Com_GetTicFraction`, `idPlayer::UpdateRenderView`). What a
picture depends on that is only worked out where something thinks is the
same for two frames or more, and they are then the same picture.
`tools/vk_host` prints a hash of each from `from=` on: with
`doom_framerate=120` and something moving no two after each other are equal.

## Savestates round-trip

`retro_unserialize` followed by `retro_serialize` describes the same
world: every object the save carried, and nothing the restore spawned
anew. `tools/retro_host` runs a serialize at frame N, an unserialize at
N+120 and a serialize again, and exits 3 unless the object list at the
head of the rebuilt state (every entity and thread, by class, in order)
equals the restored one. Anything written to the state uninitialised, or
a clock the restore does not carry, shows there or under UBSan.

More than that, a run that is restored goes on as it did the first time:
the same pictures, and the same sound but for the last bit of a sample
(where an Ogg stream is entered in its middle). `tools/vk_host` checks it:
`states=520,120,1 wander=230,3` takes a state ahead of frame 520 while it
plays by itself, runs 120 frames, restores it, runs them again with the
same input and exits 3 if a picture or the sound differs. Try several
frames and seeds, and `doom_framerate=120` with an odd frame, which is one
in between two tics. What is left of a difference is the order lights are
drawn in: a few pixels of a few steps. So:

- A new member of a class of the game is in its `Save` and `Restore`, or is
  worked out anew by every tic. Anything that draws a random number for a
  while (blood, smoke) makes all that comes after it different if it is not.
- `Restore` reads; it does not start anything, wake an entity or draw a
  random number.
- A handle of the renderer is another one after a restore: saved is whether
  there is one. A time of the screen's clock is saved as how long ago it was.
- Taking a state changes nothing. It may be asked for at every frame.
- The level that is up is not read again for a state of it: its `.map`, its
  media and its guis stay (`idGameLocal::mapKept`,
  `idUserInterfaceManagerLocal::FindGui`). So all a window has is in the state.
- A frame the frontend does not show (`RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE`)
  is run whole but for the back end, as guis and the listener go on while
  the front end draws. `unseen=300` on `tools/vk_host` and `tools/egl_host`
  hides two of three frames: the third is the picture it is without.
- A savegame file is another matter where the two differ
  (`retro_savestate_active`, `retro_savestate_input`): it is entered as a
  level is, with the keys let go and a message on the hud.
- What is new in the format is read from `INTERNAL_SAVEGAME_VERSION` 2 on;
  the next addition is a 3, and older ones still load.

The core has a state from its first frame on. With no map up
`retro_serialize_size` is not 0: the state is the menu's, and restoring
it ends the running game and returns to the menu. A 0 there is read by
frontends as "this core has no savestates", and blocks loading a game
state from the menu. `HOST_MENU_STATE=100` on the same host run checks
the menu's state, its restore over the game, and the game state's
restore from the menu.

### Run-ahead and preemptive frames have a state of their own

For a frontend's run-ahead in the same instance, and for its preemptive
frames, `retro_serialize` writes no more than a number: the state stays in the
core (`idSessionLocal::ImageSave`) and takes a few milliseconds in place of a
hundred. A few are kept, and any of them can be gone back to; those after it
are no more then. A second instance, and a frontend that does not say which
frames do not last (`GET_EXECUTION_PHASE`), get whole ones. It is made of:

- The memory of the game, its guis and the sound worlds, which is allocated in
  an arena (`neo/idlib/game_arena.c`) and copied with the globals that
  `ImageGlobals` functions name. Of an older image there are the words that
  are others in the one after it, some 100 KB for a frame. The system tells which were written where it
  can (`page_watch.c`: Windows, Linux from 6.7), else they are compared.
- What changed since in what is the engine's, noted at the first change after
  each image, with its number, and undone: the render worlds (`idRenderWorldLocal::ImageTouchEntity`), the
  decoders of sounds, models the game draws itself (`Game_AllocModel`), the
  command buffer, the areas monsters can walk in.

Whose an allocation is goes by `Mem_GameScope` and `Mem_EngineScope`
(`neo/idlib/Heap.h`). So:

- A way into `d3xp/` or `ui/` from the engine opens with `Mem_GameScope()`.
  Their calls of the engine go by the macros of `framework/EngineCalls.h`; an
  interface that is new to them gets one there. What the engine keeps and
  allocates on behalf of the game opens with `Mem_EngineScope()`.
- A global the game or a gui changes in play is named in an `ImageGlobals`.
- A change the game makes to something of the engine's that lasts is noted
  while there is an image (`Mem_GameImageNewest()`), and undone.
- What can not be undone (another level, a menu, a command, a saved game) calls
  `idSessionLocal::ImageForget`: there is no going back behind it. It does not
  happen at all in a frame that does not last (`idSessionLocal::imageAhead`).

`ahead=300,0,1,1` on `tools/vk_host` holds a whole state from after every
restore against the one from before it, byte by byte; `leads=300,1` there, and
on `tools/d3d11_host`, shows the frames that were run ahead, which are to be
the pictures of a run without it. `preempt=300,6,1` keeps the states of six
frames and goes back to the oldest ahead of every one, first with input that
is not the run's. `endstate=<file>` writes the state at the end, which is the
same with and without any of them, but for the last digits of a sound that was
just picked up again.
`HAVE_GAME_ARENA=0` builds without.

RetroArch runs neither of the two unless the core's info file (libretro-super,
`dist/info/boom3_libretro.info`) has `savestate_features = "deterministic"`.
It asks for the size ahead of the first `retro_run`, where the engine is not up
yet, and takes a 0 for no states at all; `ahead=0,0,1` and `preempt=0,2,1` on
`tools/vk_host` start as early.

That word stands for netplay as well, which compares states. So two runs with
the same input write the same bytes: what `Save` writes has to have been set,
and is neither a pointer nor what is behind a count. Two `endstate=` files of
the same run show it.

A frontend that takes `RETRO_ENVIRONMENT_SET_SAVESTATE_LIFETIME` says itself
when it is done with a state, and rewinds with these as well: there are up to
`MEM_IMAGES` then, and for so many no more than 128 MB of what was, after which
the oldest goes. Whatever is noted for each image has to be small, and is given
up where it is not: a sound has the state of its resampler in the last 16, and
is opened again at its place for older ones. What is rewound to is the game as
it was; the sound may be off by less than a sample. An older RetroArch has no
rewind with this core, as it asks for the size before there is a game.

To try it in RetroArch without a player: its test joypad (`input_joypad_driver
= "test"`, `test_input_file_joypad`) with a button for `input_rewind_btn`. A
rewind of n frames that ends m frames before the last is the picture of a run
without it that is 2n - 1 frames shorter and has the input of its first part.

A sound's decoder that is not a channel's (`idSampleDecoder::Alloc( false )`)
is no part of the images, as whoever has it is not gone back to either.

A saved game, and so a checkpoint in the middle of a fight, is put
together in memory and written by a thread of the work pool
(`savejob_run`), never by the frame. Whatever looks at saved games calls
`idSessionLocal::FinishSaveGame` first, so that the one on its way is
there.

## Sanitizers

Before a commit: ASan, UBSan and LeakSan over a level load, a thousand
frames and the savestate round trip, on `tools/retro_host` with the
demo (`make SANITIZE=address,undefined`); TSan over anything that
touches the reader or the Vulkan render thread. The sweep reads clean on
the core today; a new report in a touched file is a regression, and a
report in a file the change did not touch is a finding to report.

## Tests ship with fixes

A regression fix comes with a test that fails on the broken code and
passes on the fix, wired into `.github/workflows` where it needs no game
data (`tools/alignment`, `tools/bgread`, `tools/sinc_state`), and into
`tools/retro_host` or `tools/vk_host` where it needs the demo. A
verification blind spot that let a break through becomes a workflow
lane, not a note in a checklist.

## Portability

Every touched C++ file is cross-compiled for Windows with mingw-w64 and
built on Linux before delivery; a C file added to the core or its tools
is C89 (`-std=c89 -ansi -pedantic -Werror=pedantic
-Werror=declaration-after-statement`), with `/* */` comments and
declarations at the top of the block, and builds with both toolchains.
`neo/sys/libretro-common` is a plain copy of RetroArch's
`libretro-common/`, never the standalone repository: it takes only the
files this core builds and the headers they reach. See
"libretro-common: RetroArch first".

## Quake 4

`com_quake4` is set where the mounted data is Quake 4's. One core plays
both games, and a change for one leaves the other as it was: Doom 3's
reference frames stay the same.

- **Where its game code comes from.** All of it is written here, under
  this core's licence, from the game's data files (its defs, scripts,
  guis and maps, that say what is there and what it is called) and from
  how the game plays. No code of its SDK is copied or read for it, which
  has a licence that does not go with ours, and its game library is not
  taken apart.
- **No file of the game, or part of one, is in the tree.** A test makes
  its own.
- **The free demo** (`quake4-linux-1.0-demo`: `game/airdefense1`,
  `game/airdefense2`) is for trying a change without the game. Its images
  are `.dds` files by their own names and in `progimg/`, with no `.tga`
  beside them: `neo/renderer/quake4_dds.c`, `idImageManager::quake4Demo`.
- **It mounts nothing of Doom 3's.** A `base` in its install is dropped
  from the search path (`idFileSystemLocal::DropOtherGame`).
- **What is missing is left out, not an error.** A class there is no
  code for leaves something of its name for scripts to find
  (`idGameLocal::SpawnEntityDef`), a script event nothing responds to
  does nothing (`idEventDef::DefineScriptEvents`), and the level goes on.
- Its player, weapons and characters are script objects, as Doom 3's
  are: `neo/d3xp/script/quake4_script.c`. All characters are one object,
  `quake4_actor` on `idAI`. What one can do is in its def (`action_*`
  keys), and which of it comes next is decided in
  `neo/d3xp/ai/quake4_ai.c`, tested by `tools/quake4_ai`.
- **Effects (`*.fx`)** are read and drawn by `neo/renderer/quake4_fx.c`,
  tested by `tools/quake4_fx`. Nothing is kept of a particle: where it is
  follows from the effect's seed and age, so a save has one small record
  for each effect (`idQuake4Effects`, `neo/d3xp/Fx.cpp`). They are no
  entities, and their pool is made at the start.
  Sprites fade where they go into a wall and are drawn at half resolution
  as Doom 3's particles are (`quake4fx_depth`).
- **A level's script waits for its characters.** An order (`scriptedMove`
  and the like) always ends, also where there is no way to the place. A
  character still hidden is not in its place yet, nor dead.
- **Turrets and bosses** are characters too: any `rvMonster` class is.
  One without `use_aas` stays where it is and shoots in bursts
  (`minShots`, `maxShots`); one with `fx_landing` is dropped first. A
  shield (`shieldHealth`, or a boss that asks its level for a recharge)
  is in `quake4_ai.c`. A character that a script animates while it is
  hidden comes out for that, if it is a `cinematic` one.
- **The last bosses are told what to do by their levels**, one move after
  another and by name (`setNextAction`, `forceTakeoff`, `separate`). The
  queue of it is `quake4_ai_boss_t` in `quake4_ai.c`; the script object
  asks for the next (`quake4Boss`) and says how far it is
  (`quake4BossStep`). `setNextAction` has to say yes at some time, or the
  level's script waits for ever.
- **A trigger's script gets who set it off**, or the trigger itself where it
  has `triggerWithSelf`. An `ai_trigger` that something in its level
  triggers looks at its characters from then on, and not before.
  With `_callWithTargets` it runs once for each target, which it gets, and
  those are not triggered. `call1` and so on are more of them, and words
  after a name are what goes with it (`idTrigger::Quake4Calls`). A name
  without a namespace is looked for in the level's own first and then in
  all. `triggerFirst` is made ready whichever way the player looks.
- **`inline` scenery is solid** where its level does not say otherwise: the
  level's own surfaces show it, and its entity is what one walks on.
- **An order brings a hidden character out.** Nothing else shows those that a
  script moves or animates. A spawner first brings out the hidden ones among
  its targets, as part of its `count`.
- **Whoever fights at the player's side can be walked past** after a push of a
  moment (`idPlayer::Quake4PassFriend`): their halls are too narrow else.
- **What a level waits for never sleeps.** Characters out of sight do
  (`CheckDormant`), but not one that has an order to end or is on its way
  into its tether (`idAI::Quake4HasOrder`). An order takes the place of the
  one before, also of an animation that goes on and on.
- **An `ai_trigger` counts a spawner among its targets as all that it
  brings**, and goes off once the last of them is dead. It does not trigger
  it.
- **A name with a number at its end is that one animation.** `Name()` leaves
  the number away, so ask `HasAnim` and not the list.
- **Projectiles** do what their keys ask on their way and after they burst
  (`Event_Quake4*` in `Projectile.cpp`) with events that post themselves
  again. A save holds events as they are, so new keys go the same way.
- **A blast** counts a character once: his head is an entity of its own and is
  left out when his body is in reach. What it pushes the player with is
  bounded in `idPlayer::Damage`; the game's own numbers go up to 150000.
- **`script_init` runs when a character is there**, so for one with `hide`
  when it comes out (`idAI::Quake4Begins`): it jumps out of somewhere then,
  or begins a fight.
- **One that flies goes where its animation takes it** while it has no way of
  its own (`idAI::FlyMove`), such as out of a casket.
- **A scripted jump begins right on its mark**: windows are as wide as those
  who go through them.
- **A door told to open twice at once opens.** Levels target both halves of
  a pair, and the halves are one team (`idMover_Binary::Use_BinaryMover`).
- **The end of the game** is `guis/gameover.gui` over the last level, whose
  speaker plays the music (session command `credits`). A level's sound fades
  end with it.
- **Lifts** say to their screens which floor is the first, the last and this
  one (`idElevator::Quake4ShowFloor`), hear `up` and `down` as well as a
  number, and trigger `floorTarget_<floor>` when they come there.
- **A thing's script ends with the thing** (`_quake4state` threads): one that
  waits for what is gone goes round without end, and that ends the game.
- **A screen with a button is not shared** between things with the same
  `.gui` file, not even while it is switched off (`FindGui`): what floor a
  lift is on is in it.
- **Nothing a level's screen says may end the game.** Most have a place for
  a script and no name in it.
  A script can have what goes with it in the same quotes, with a space between
  (`runScript`, `idEntity::HandleGuiCommands`).
- **A notice of an objective lasts five seconds** (`QUAKE4_NOTICE_TIME`):
  levels wait that long before the next. `guis/wristcomm.gui` closes the kind
  that came last only, so the other is closed before one comes up.
- **Rockets that weave** (`driftOffset`, `driftRange`) go by the time since
  they were launched (`quake4_drift.c`), which is kept with their keys. What
  that adds to their velocity is taken off again before anything else looks
  at it. How the numbers are to be read is a guess from their sizes.
- **Poison, acid and fire** hurt again each `dot_interval`
  (`idActor::Quake4Lasts`), and a second hit begins that anew.
- **Who somebody is** (`def_persona`) is an entityDef with a face, a name, a
  squad and a voice. It goes between what the level says of a character and
  what its class has (`idGameLocal::SpawnEntityDef`).
- **What they say of themselves** goes through `idAI::Quake4Says`: not in a
  scene, not over a line of its own or of a comrade near it, and by the chance
  of `announceRate`. `editor_var lipsync_...` in `def/ai/actor.def` has when
  each is for. A key can have a number behind it: `idAI::Quake4Line` picks one.
- **A tech repairs armor**, a medic heals; both by the same keys.
- **Cover** (`tactical_cover`) is in the `.aas32` files, `features`: how high,
  which way it covers, and where one can lean out: 2 left, 4 right, 8 over
  it. `quake4_cover.c` judges the places, `idAI::Quake4FindCover` picks one
  that nobody has and that it can shoot from, `state_Cover` fights from it.
- **How they fight** is in `attackRange`, `aggressiveRange` and `tactical_*`
  (`idAI::Quake4Stand`): one with no `tactical_ranged` runs at its enemy, one
  that can do both does so within `aggressiveRange`, the others stand where
  `attackRange` ends. `actionTimer_*_rate` is between any two attacks of a
  kind, from the end of one on: that is what has one run between its shots.
  A whip only has its own rate. `strafe` is done all through a fight, the
  other evasions when hit; `idAI::Quake4Evade` picks the side with room, and
  pushes what flies (`strafe_speed`, `evade_speed`).
- **What hovers has guns and no animation for them** (`<gun>_minShots`,
  `_maxShots`, `_fire_rate`, `joint_<gun>`): `idAI::Event_Quake4Volley` fires
  them one shot at a time while it flies about, `idAI::Quake4Circle` flies.
- **A hit only stops them from `painThreshold` on** (`quake4_ai_flinch`), and
  not again until `actionTimer_pain_rate` after that. All hits of one frame
  count together.
- **An animation has its own speed** (`rate` in the defs, `idAnim::Quake4Rate`).
  `idAnimator::AnimLength` is how long it takes with that, `idAnim::Length`
  how long it was made. One as short as a shot of a burst is played to its
  end, whatever blend a script asks for (`idAnimState::AnimDone`).
- **Load another ragdoll into an emptied figure** (`idAI::Quake4Split`).
  `idAF::Load` keeps bodies and constraints of the same name where they are,
  and a save is read in the order of a fresh one.
- **What an animation asks for by name** (`object_call`) that the script
  object does not have goes to `idAI::Quake4Frame`. A name that is not there
  either does nothing and says nothing: look for those first when an enemy
  seems to leave something out.
- **A script has an entity as a number and a stamp** (`idProgram::EntityValue`):
  numbers are used again, and a script that waited for something that is gone
  went on with a bullet. Never put `entityNumber + 1` into a script value.
- **`use_aas` alone does not make it a character.** `SpawnEntityDef` leaves
  `idAnimated` what it is: a dropship has that key and is not to be shot down.
- **What a harvester has lost is in its spawn args** (`part_N_health`,
  `quake4_lost_<joint>`), its hidden surfaces and its `animPrefix`, all of
  which a save already holds: nothing new for the save format. Its
  animations are without the frames that fire, so `Quake4Aside` posts
  those of its whips and rockets.
- **A new action gets a row where it belongs in `quake4_ai_table`, and a slot
  after the last one**: a save has them by slot. `idProgram` still takes saves
  of layout 9, whose minds end at `mind_more`. `failRate` in the defs is how
  soon it tries again, not a chance. Between blows and evading, the action
  that could have been done for the longest is next.
- **What goes on after a load is to be what went on without it**
  (`tools/vk_host`: `states=` with `wander=`, exit 3 when a picture or sound
  differs). So a save has all that the next tic looks at, also a button that
  is still held or whom the player walks through. What is added is read by
  the number of its layout (`idProgram::Quake4Layout()`, now 12; 9 to 11 are
  still read). What needs another entity is put right at the end of
  `InitFromSaveGame`, not by an event: others think before it
  (`idMover::RestoreSpline`, a fighter on its way fired from where it was
  spawned). Nothing may be drawn or done in the order things happened to be
  made in: effects are drawn last, by their place in the pool
  (`R_OrderEffects`), and layers of one in the order of its file. A gui saves
  a running fade by the window and the number of the variable, also for a
  part of a color. The display on a gun that is not in hand is not saved.
- **What a blast does to the player** is in the damage's def: `dv_` sees
  double, `tv_` darkens the edges, `hl_` is how long and how far he hears
  less, with `snd_hl` ringing. Both of two
  linked consoles start that one, as a sound draws a number. Classes 0 and 1
  (a level's drones) fade; levels use 1 and 3 for scenes of their own.
  `deathPush` throws the body, and `damage_flesh` is for what bleeds.
- **A weapon in the view is shorter than it is made** (`foreshorten`), and has
  its place from `viewStyle_shouldered_<name>` or `viewStyle_q3_<name>`
  (`g_gunViewStyle`). `idAnimator::quake4Foreshorten` does it to the joints,
  so that light, effects and the displays on it follow; what is moved along
  the barrel for it is to be as much shorter (`idWeapon::MuzzleRise`).
- **A marine's head says itself which joints it has from the body**
  (`copy_joint1` and on, in the def of `def_head`). `ai_no_look` and
  `ai_look_head_only` are flags of an animation.
- **The game's guis wait to be told.** Each `onNamedEvent` in them that
  neither the source nor a script nor a level sends, and each `gui::` value
  nobody sets, is something the player does not get to see: look for those
  (the crosshair's names and marks, where a hit or a missile comes from, what
  is left in a gun and the scope's lock were all there, and dark). What was
  sent last is kept in the gui's own state (`quake4_aimed`, `quake4_missile`,
  `quake4_ammo`, `quake4_lock`), which a save has already. `rotate` turns to
  the left. Still not sent, for it is not known when: `showBrackets`,
  `electricWarningOn`, `shock_stall`, `static_on`, `showCrossUsable`.
- **Load a save in a session of its own** when what is saved changes. In the
  one that made it, sounds and models it needs are still there: effects were
  restored before the sounds of the save, and only that showed it.
- **Levels that are come to twice** are not to be loaded without saying which
  time it is (`devmap "game/process1" first`): it cannot be finished then.
- **The game's defs say what their keys are for**, in `editor_var` lines.
  Compare those that levels use with those the source reads before a key is
  taken to do nothing.
- **What is built into a weapon** (`wpmod_*`) is an item with
  `inv_weaponmod` among what the player has, and so goes with him.
  `idWeapon::Keys()` are the weapon's with those of what is built into it:
  read a weapon's keys through that and not from its def.
- **Where characters stay and do not go** is said by things in the level:
  tethers (`idQuake4Tether`: a radius, a line, or a named location, and
  the spot itself where the level names none) and `ai_avoid`
  (`idQuake4Avoid`), which is in the way of one side as an obstacle is.
  A tether comes before a leader: who has both does not follow out of it.
  Who is held by one and does not see its enemy goes about in it until it does.
  The middle of one can be past the edge of a roof, where no route leads: who
  flies goes straight there as far as it is let (`idAI::Quake4FliesIn`).
  A tether that is the target of a character is an order for who comes out of
  a spawner, not for whoever kills it: `idAI::Killed` leaves the killer out.
  Outside of a tether with `forceRun`, it stops to attack only every two
  seconds, or when its enemy is next to it (`Event_Quake4Action`).
- **Repair bots weld** while an order has them play `repair`
  (`idAI::Quake4Weld`): a beam from each arm as far as `repairEffectDist`, by the
  frames their def has in a comment. Whoever flies and comes to rest against a
  wall that near to where an order sends it is there (`Event_Quake4OrderNear`).
- **A grunt below `health_rageThreshold` roars once** and then comes at its enemy
  with its fists (`idAI::Quake4Rages`). It shoots again where there is no way, or
  a tether holds it. `quake4_raged` among its keys says that it did.
- **Hover tanks keep their distance** (`idAI::Quake4BacksOff`): the first number of
  `attackRange` is for who flies. Who walks has an `aggressiveRange` as large,
  and charges instead. Flyers with `directionalMovement` face their enemy on the
  way (`idAI::FlyTurn`).
- **Ramming** (`idQuake4Vehicle::Crush`): `vehicle_damage_scale` is for what an
  enemy takes, `vehicle_impact_damage` is what the vehicle takes from it.
- **Particles land** where their effect has an `impact` block: they bounce, or are
  gone and leave a splash (`quake4fx_land`, `quake4fx_landed`). Nothing is kept
  of it: the game measures the floor at nine places when the effect starts
  (`idQuake4Effects::FindFloor`), and the rest follows from seed and age. Only
  floors, not walls. The floor is not in a save, so it may depend on nothing but
  where the effect is.
- **`model` particles** are one surface for a segment (`R_Quake4FxShapes`). Those
  whose model is not in the game (`rock_chunk.ASE`) stay invisible.
- The blur of medlabs and the heat of the tram gun are switched off in the
  game's own files.
- **Who is left in a lift shaft walks out of it.** Obstacles over lifts
  (`func_aas_obstacle`, `start_on`) are never lifted.
  Who stands in one is found by `Quake4ClosedAreaNum`, for his own place only,
  and gets out by `idAASLocal::Quake4RouteOut`. No route leads in.
- **An order that is called off takes its animation with it.** A looping one
  plays in `Torso_Order` and nothing walks while it does, so `state_Idle`
  leaves that; levels wait for whoever should be walking.
- **Vehicles** are one class, `idQuake4Vehicle` (`neo/d3xp/AFEntity.cpp`):
  what one has and can do is in its defs, part by part. The numbers (how
  it hovers, walks, turns and fires, its shield) are in
  `neo/d3xp/quake4_vehicle.c`, tested by `tools/quake4_vehicle`. For a
  player it runs in the player's own frame, so nothing of the controls is
  a frame late; what is bound to a mover runs after it. A tank with a
  driver is not moved by the rigid body physics, which stop at each contact.
  Who sits behind a hull (`idQuake4Vehicle::Shields`) is hit by nothing, his
  own shots included, and a hurt trigger whose damage has `ignore_vehicles`
  leaves both alone.
- **Who hurt something may be gone** when that matters (a barrel that blows
  up seconds later): keep an `idEntityPtr`, never a bare pointer.
- **What runs on tracks** (trams, the medlabs' tables, cranes) is
  `idQuake4Rider` and what is made of it (`neo/d3xp/Mover.cpp`): it goes
  along an `idSplinePath` at a speed and from its end into one of the
  path's targets. The numbers are in `neo/d3xp/quake4_track.c`, tested by
  `tools/quake4_track`. A tram's doors are collision models of its physics,
  out of the way while it pushes.
- **What flies about** and hurts nobody (casings, chunks, a barrel's lid)
  is no entity either: a piece's way since its last bounce is worked out in
  `neo/d3xp/quake4_debris.c`, tested by `tools/quake4_debris`, and there
  are at most `QUAKE4_MAX_DEBRIS` of them, next to the effects' pool.
- **What a wall is made of** can differ over a texture (`materialImage`).
  All that is kept of that picture is a map of at most 64 by 64 numbers
  (`neo/renderer/quake4_types.c`, same test), read as the level's images
  are. `idRenderWorld::Trace` says what is drawn where it hits.
- **Objectives** are shown by the gui of the player's `wristcomm` key,
  which lies over the hud and stops nothing.
- **Any rate of frames.** Quake 4 obeys both framerate options as Doom 3
  does. With Fixed the game itself runs at the rate that is set, so
  nothing may be "so much a frame": a step is worked out over
  `gameLocal.msecPrecise`, a value a def has for a frame is one for a
  sixtieth of a second, and a gun's next shot counts from when it could
  have fired, not from the frame that did it. With Interpolation the
  pictures between two frames are the renderer's: what a view turns with
  is turned in between as well (`idPlayer::CalculateRenderView`,
  `idQuake4Vehicle::Between`). Compare a change at 60, 120 and 240.
- **Some levels are come to twice.** `nextMap` says which time it is after
  the name (`game/process1 first`). It is in `si_entityFilter` and in
  saves, and an entity with a `filter_` key is there only that time.
- **Collision comes from the game's own `.cm`**, whatever its checksum. One
  made of the `.map` here lacks the brushes in groups (`func_group`), so a
  floor here and there, and is not saved.
- Voices are in a directory for each language: `sound/vo/` in a sound
  shader is `sound/vo_<sys_lang>/`, or `sound/vo_english/`.
- **A character has its place in saves.** What is added to `idAI` or any
  other class for it is saved behind `com_quake4`, so Doom 3's saves
  stay as they are. When what is saved for Quake 4 changes, raise the
  number in `idProgram::CalculateChecksum`.

- **Its texts are Doom 3's with a 1 before the number** (`#str_07021` is
  `#str_107021`): `idLangDict::GetString` looks for that one second.

## Netplay

The core has a netpacket interface, so a frontend's netplay is Link Play
(`neo/sys/libretro/link_port.c`, `idSessionLocal::LinkFrame`): each player has
a game of its own, and no savestates go between them. All open Link Play in the
main menu, and any one starts: who has the page open then is in the game,
two to four of them. To try it with one machine, start RetroArch processes with
`--host` and `--connect 127.0.0.1`, each with its own save directory; `linkPlay`
in an `autoexec.cfg` opens the page. At the end of a game the console says how
many comparisons of the games agreed.
`tools/link_host` runs up to four consoles in one process, and `wander=` plays
on each.

**Every console runs the whole game**, tic by tic by every player's commands, in
a co-operative game and in a deathmatch, of Doom 3 and of Quake 4. Nothing of
the engine's own network game goes over the cable. In a deathmatch
(`idGameLocal::versus`, `idSessionLocal::coopVersus`) each console is the
server of a match of its own, and `localClientNum` is who plays there. If the
games part, the match begins again.

- **Who plays here decides nothing in the game.** `localClientNum` and
  `GetLocalPlayer` are for what he sees and hears. What draws from
  `gameLocal.random` or turns a view, and so a gun, is done for every player or
  for none; what the sound world says of loudness is not asked. To look for a
  break of this, set `COOP_HASH_TICS` to 1 and have `link_host` play.
- **A player has a number, and an end of the cable.** The number is his rank
  among those who began the game; `coopEnds` has the end. Ends come and go
  while a game is on, numbers do not.
- **What the campaign does to its player it does to all**: a method of
  `idPlayer` that is such a thing starts with `idCoopMirror` (`Game_local.h`).
  What one finds is found for all, and who dies comes back beside the nearest
  of the others.
- **Somebody can come into a game that is on** (`CoopAdmit`). In a
  co-operative one all stop, player 0 saves the game and sends it, and everyone goes on from that,
  as they do after a parting. He is spawned ahead of the first tic after it
  (`idGameLocal::CoopJoin`), the same on every console. What begins a level
  (the start's targets) is for player 0 alone to set off. In a deathmatch all
  begin the map again (`CoopAgain`), and player 0 says how the match stands:
  scores and time go on from there. That is also what a parting does to one.
  The others stop for the last of it only: who asks is told the level, loads
  it while they play on (`LINK_AHEAD`), and asks again with it there
  (`B3MENU_READY_ASKED`). Until he is let in he can go back, and nothing of
  his is in the game.
  He says which level he has; when the players go on to another meanwhile he
  is told (`LinkTellLevel`) and loads that one alongside them.
- **A console that loads a level still listens** (`idSessionLocal::Frame`).
  Player 0 may have stopped a tic short of the change, and sends the game as it
  was then: a saved game is more than the cable's queue holds.
- **A campaign goes on another day** from the last level it came to
  (`idSessionLocal::CoopKeep`, `savegames/linkplay.kept`). Every console writes
  the same file when the players change level; the one whose player chooses
  "Continue at" sends his, and all take it from that, his own console too. It
  may come from anyone, so `LinkKeptDicts` looks at all of it before it is read.
- **Who leaves is out from one tic on**, the same everywhere: player 0 says
  which (`COOP_MSG_LEAVES`). When player 0 leaves, or only one is left, the game
  is over.

When a command is made and when a tic is run is up to
`neo/sys/libretro/link_pace.c`: nobody has more of the lag than the way to the
others takes, and the game moves evenly over a network that does not.
`make -C tools/link_pace` shows what it makes of several; `lag=`, `jitter=` and
`stall=` give `link_host` a network. What goes over the cable has a version,
`B3LINK_VERSION`: count it up with any change to a message, or to what the game
does with the same commands.

## The Metal renderer

`neo/renderer/metal/` is the device side for macOS, iOS and tvOS, behind
the same `vkb_` description every native renderer answers
(`native_dispatch.c`). Its rules, beside the ones above:

- **C89, and no Objective-C.** Every file is a `.c` that MSVC's C89 would
  take. Metal's objects are sent their messages through the Objective-C
  runtime (`MTL_CALL`), never a message that returns a struct, and the
  core links `libobjc` alone: no `.m`, no `.mm`, no Metal header, no
  framework named at the link.
- **Shaders are AIR, made from the GLSL.** `neo/renderer/metal/air/*.h`
  is built by `tools/metal_shaders/compile.sh` from
  `neo/renderer/vk/shaders`, the source every bytecode backend has, and
  committed. No Metal shading language is written anywhere, not into a
  temporary, and nothing compiles a shader at run time. A change under
  `vk/shaders` rebuilds the AIR in the same commit;
  `tools/metal_shaders/check.sh` fails on AIR that is not the GLSL's.
- **A new `air.` name is unproven until a Mac has run it.** `gen_air.py`
  lists the ones it writes. One it did not write before is named in the
  commit that adds it, and is not called working until Metal on a Mac has
  drawn with it.
- **Nothing waits for the GPU.** No `waitUntilCompleted`, no lock, no
  sleep, no clock. Memory the CPU writes for the GPU (the frame slots'
  rings, the staging chunks) is written again only when the command
  buffer that read it says it has completed, which is asked with
  `status`. Where every other slot is still on the GPU the frame carries
  on in the ring it has (`metal_slots_shared`): it never waits and never
  skips.
- **The frontend's queue, and its turn.** Everything is committed on the
  queue the frontend lends, before `video_refresh`, and the frame is a
  texture handed over with `set_texture`: no copy of it is made, and the
  display transform that works in place swaps two textures rather than
  copying one. The render interface is called on the thread that calls
  `retro_run` and no other (`metal_frame_handoff`, `metal_present`).
- **Every state is made when the context comes up or at a warm.** The
  libraries and functions at `metal_start`; pipeline and depth-stencil
  states at `metal_warm`, from the one function that makes a draw's keys
  (`mtl_keys_from_draw`), so a warm and a draw cannot disagree. A state
  made at a draw is a miss, counted as on every renderer.
  During a level load the work pool's threads make the pipeline states
  (`metal_warm_ahead`), and a draw that needs one still being made makes
  its own: nothing waits for a thread.
- **Passes are a tile GPU's.** A pass opens at its first draw. A clear of
  the whole target before it is the pass's load action; a draw that
  covers the target unblended makes the load `DontCare`; anything else
  loads, and is counted (`metal_pass_loads`). Depth and stencil are
  stored only where a later pass reads them and never at the end of a
  frame. A change that adds a pass, or makes one load what it used not
  to, says why.
- **What Metal has not got is counted, not faked.** The depth bounds
  test is dropped (`metal_depth_bounds_dropped`), and shadow volumes are
  built by the engine (`metal_shadows_available` is 0).
- **No Mac, no "works".** `tools/metal_host` holds the backend against
  the Vulkan one on a stand-in for Metal (`mtlsim`), under the
  sanitizers too: `make -C tools/metal_host check`. That shows the
  backend's use of Metal follows the rules the stand-in knows, and that
  the AIR computes what the SPIR-V does. Whether Apple's Metal takes the
  AIR and draws the same is shown only on a Mac, and a change is
  described by what it was run on.

## Copies of the scene

`_currentRender`, `_scratch` and the like count rows from the bottom in
materials and in the game, as GL has them. The Vulkan, Direct3D and
Metal renderers keep them from the top; `RB_VK_CopyTextureMatrix` turns a
stage's texture coordinates round, by `idImage::copyHeight`. A shader
that reads one by screen position does it by itself.

## libretro-common: RetroArch first

`neo/sys/libretro-common/` is a copy of RetroArch's `libretro-common/`
(https://github.com/libretro/RetroArch), file for file. No file there is
ever edited in this core.

- **Upstream first.** Anything the core needs changed in libretro-common
  (a fix, a new function, a new mode of an existing one) is made in
  RetroArch's `libretro-common/` first, as a patch against RetroArch,
  with its test under `libretro-common/samples/`. Once RetroArch has it,
  the core takes it by a resync. A core adaptation that is not a
  libretro-common change goes in the core's own files.
- **A resync is a copy, never a merge.** Every file here that RetroArch
  has is replaced by RetroArch's, so a change made only here is deleted
  by the next resync. Before one, compare the two: anything this copy has
  that RetroArch's lacks goes upstream first.
- **Bring in what the new files need.** A synced file that now needs
  another (a new source, a new header) brings it along, and the new
  source is added to every build that lists its neighbour: the
  Makefiles, the Android and CMake builds, the test scripts.
- **Follow moved declarations.** Where a function moved to another
  header, every call site includes the new one. A clean build of the
  core has no implicit-declaration warning: GCC 14 makes it an error, and
  older compilers cut the returned pointer to an int.

The resampler's `state()` came that way: what the core needed of the
module went into RetroArch's interface first and arrived here by
resync.

glsm, the GL state tracker RetroArch no longer ships, is this core's
own: it lives in `neo/sys/libretro/glsm/`, not in libretro-common.
