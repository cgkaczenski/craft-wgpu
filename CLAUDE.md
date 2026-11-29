# Notes for agent sessions in ourCraft

The work is planned in [`docs/next-roadmap.md`](docs/next-roadmap.md). Each
track there is one branch, usually done by one session in its own git worktree
(`.claude/worktrees/<name>/`). Read that file's "Working in parallel" section
before starting a track.

## Optimization work: add what you learned

Speed work is planned in
[`docs/optimization-roadmap.md`](docs/optimization-roadmap.md) (items O0 to
O14). A session that builds one of its items adds what it learned to that
item's **Learnings** block before the user reviews the work: dated bullets
with the branch, what was measured (and where, at what frame size), what
surprised you, what didn't work and why. If it changes the plan for a later
item, edit that item and say so. Anything that matters beyond the item also
gets one line in the file's "Learnings so far". The file's "Keeping the
learnings" section has the format.

## The user reviews before anything is committed

Don't commit until the user says so. When the work is ready, leave it
uncommitted in the worktree, give the "How to check it" section below, and
wait. The user plays the build and either asks for changes or says to commit.
Then commit on the track's branch. This holds for every round: after a change
the user asked for, give "How to check it" again and wait again. Never merge
into `main` and never push unless the user asks.

## When the work is ready: tell the user how to check it

The user plays each track's build before it is committed, and again before it
is merged into `main`. So the report of any session that worked in a worktree
ends with a **"How to check it"** section, written for the user to follow
without help. It has:

1. **The build is current.** Rebuild the worktree's `build/` after the last
   change (`cmake --build <worktree>/build -j8`) and say so. A build older
   than the code doesn't count.
2. **One command per thing to check.** Give each in its own `bash` block, with
   the full absolute path to the worktree's executable
   (`/Users/chriskaczenski/game-dev/ourCraft/.claude/worktrees/<name>/build/ourCraft`)
   and the env vars that put the user in the right place (`OURCRAFT_WORLD`,
   `OURCRAFT_SPAWN`, `OURCRAFT_LOOK`). Use a world the user can spare, such as
   `test2Tmp`, never one of their own worlds. The exception is a check that
   needs a normal join (for example, a save that `OURCRAFT_SPAWN` turns off).
   If so, say that.
3. **What to do and what to look for.** Give the keys to press and the spot to
   walk to, and describe what right looks like ("the grass under the torch
   turns to dirt, and grows back about 2.5 seconds after you pick it up").
   Also give the log line that shows it worked, if there is one.
4. **Settings to compare.** Give each new setting's name, where it is, and the
   value that brings back the old behaviour.
5. **Side effects.** The worktree's `resources/worlds` is a link to the main
   checkout's worlds, so anything the build saves (blocks, inventory, last
   spot) lands in the user's real worlds. Name every file or world the build
   writes to, and say what happens if the user then opens that world with
   `main`'s build.
6. **Known gaps.** Anything from the "Done when" that isn't met, anything not
   checked in the game, and anything that behaves in a way the user might not
   expect.
7. **Where it is.** The branch by full ref (`refs/heads/...`), and that the
   work is not yet committed, merged or pushed.

The user's game settings in the worktree (`playerSettings/`) are the worktree's
own copy, so say whether you copied them from the main checkout, and when.

## Agree on the plan before building

Before writing code, make sure you and the user agree on what will be built.
If the task leaves room for more than one reading, ask. That covers how
something should look, what should change and what should stay as it is, and
whether to change behaviour the task doesn't mention. Ask in one short message
with the specific choices, and wait for the answer. A brief written for you
(a roadmap item, a session prompt) doesn't settle these questions just because
it doesn't mention them. When the user has already answered, don't ask again.

## Only what was asked

Change only what the task or the user asked for. If something else looks
wrong (a pose, a size, a setting), say so in the report and ask. Don't change
it on your own. That includes making an old behaviour a setting, changing a
default, or "improving" something next to the change.

## Running the game from a session

- **One game at a time, for now.** Every copy of the game hosts its world on
  UDP port 7771 (`server.cpp`, `createConnection.cpp`), so a second copy
  can't start its server ("Problem starting server"). Before a run, check
  that no game is running (`pgrep -lf ourCraft`), including the user's own
  and other sessions' games. If one is, wait for it to close.
- **Screenshots don't need the screen.** `WGPU_SCREENSHOT_FRAME=N` and
  `OURCRAFT_INPUT` (see `glfwMain.cpp`) read the game's own frames back. Never
  capture the user's screen to check a frame.
- **Back up the settings right before each run,** and restore them only if
  that run changed them.
- **Ask the user before any timed test.** Look changes get one short
  screenshot run.
