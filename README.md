# h — config-driven herdr session runner

`h` starts herdr tabs and workspaces from named layouts. Layouts are data
in `~/.config/herdr/layouts.yaml`. Adding a layout never touches code.

## Install

```
curl -fsSL https://raw.githubusercontent.com/PhilippOesch/herdr-layouts/main/install.sh | bash
```

The installer clones this repo to `~/.local/share/herdr-layouts`, links
`h` into `~/.local/bin` and copies `layouts.example.yaml` to
`~/.config/herdr/layouts.yaml` when that file does not exist. It never
overwrites a file and never installs dependencies: it warns about
missing ones and about `~/.local/bin` missing from PATH.

To update, run the same command again. It pulls the clone.

## Usage

```
h                    pick a layout interactively (fzf or a numbered list)
h <layout> [values]  run one layout; values fill open slots in order
h -h | --help        usage
```

Values fill the layout's open slots in declaration order. Any slot left
open is prompted for instead. Nothing is asked when every value is given.
The folder prompt runs in your zsh, so TAB completes directories
exactly like cd: your zstyles apply. Without zsh it falls back to
Readline path completion.

Preconditions: run inside a herdr pane (`HERDR_ENV=1`) with the `herdr`
binary on PATH. Git is only needed when a layout uses `$REPO` or a
worktree target without `repo:`.

Before anything is created, every value is filled and every check runs:
inputs, branch existence locally and on origin, path collisions, and an
existing workspace (workspace layouts) or tab label (tab layouts). Only
then are worktrees created and herdr called.

Dependencies: `yq` (mikefarah v4), `jq`, `fzf` optional.

## Layout types

A **tab layout** is one pane structure plus a placement:

```yaml
layouts:
  ide-worktree:
    description: IDE panes in a fresh worktree
    placement: workspace        # tab | workspace
    target: { ... }
    panes: [ ... ]
```

- `placement: tab` opens a new tab in the workspace herdr has focused.
- `placement: workspace` opens a new focused workspace around the tab.
- `label:` optional tab label (workspace label for `placement:
  workspace`): a literal, `ask` (a slot) or a `$VAR`. Without it the
  label is the branch (worktree) or the folder basename.
- `target:` optional when every pane carries its own `target`.

A **workspace layout** is a named list of tabs. The first tab creates the
workspace. Later tabs are added to it:

```yaml
layouts:
  daily:
    description: Standard day setup
    workspace:
      name: daily               # may be ask, then it is prompted
      tabs:
        - target: { kind: folder, path: "$REPO" }
          panes: [ ... ]
        - target: { kind: folder, path: ~/code/home-repo }
```

Workspace tabs may carry:

- `label:` like on tab layouts. On the first tab it renames the tab the
  workspace was created with.
- `when: "$VAR"`: the tab is skipped when the var is empty.
- `target:` optional when every pane carries its own `target`.

Both layout types may carry:

- `focus: false` (default `true`): every create call uses `--no-focus`.
- `vars:` see below.

## Vars

```yaml
vars:
  name: { ask: true, forbid: "/ " }
  app: { ask: true, default: "" }
  ticket: ask
```

Each var is a slot, asked once (or filled from the arguments). Vars come
first, in declaration order, before every other slot. A var is used as
`$NAME`, its name in uppercase, in any string field (`app` is `$APP`).

- `ask`: required, an empty answer is an error.
- `{ ask: true, default: <string> }`: an empty answer takes `default`
  (`default: ""` is allowed).
- `forbid: <chars>`: the value must not contain any of these characters.
  `review` uses `forbid: "/ "` so the name works as a folder name.

## Target

Every tab has one target.

```yaml
target:
  kind: worktree                # folder | worktree
```

**folder** opens an existing directory. Fields:

- `path`: required. A literal path or `ask` (prompted).

**worktree** opens or creates a git worktree. Fields:

- `branch`: required. A literal branch or `ask` (prompted).
- `path`: optional. Defaults to `$REPO/.worktree/$BRANCH`.
- `base_ref`: for new branches. `ask` (default) questions current vs
  default, `current` takes the branch you stand on, `default` takes the
  repo default branch, anything else is a literal ref.
- `existing`: what to do when the worktree is on disk. `open` (default)
  opens it, `error` fails the layout.
- `default`: the branch to use when the answer (prompt or var) is empty.
  Without it, an empty branch is an error.
- `repo`: path of the repo, e.g. `~/code/app` (bare repos work). Accepts
  `~` and layout vars. See below.

**Targets with `repo:`** are resolved with git only and opened as a
folder:

1. If any worktree of the repo has the branch checked out, at any path,
   that worktree is opened.
2. Otherwise `path` is required: without `path` the target is lookup
   only, and no match is an error. Nothing is created or fetched.
3. With `path`, `existing` applies; else the worktree is created at
   `path`: an existing local branch is used as is. A missing branch is
   made from `base_ref`: `base_ref: remote` fetches `origin/<branch>`
   and creates a local branch tracking it (a named error when the
   branch is not on origin; needs `repo:`). The other `base_ref` values
   work as above, relative to that repo.

Targets without `repo:` use `$REPO` and herdr's worktree commands, as
before.

Worktrees under `$REPO/.worktree/` are kept out of git status via
`.git/info/exclude`. Worktrees placed elsewhere skip that guard.

## Panes

The first entry is the root pane. Herdr creates it with the tab. It may
carry `agent:`, `cwd:`, `target:`, `run:` and `name:`, nothing else. Omit `panes:` for one plain
shell:

```yaml
panes:
  - cwd: "$REPO/src"            # root pane
  - split: right                # splits the root pane
    size: 30                    # percent the NEW pane takes
    agent: pi                   # any herdr kind, e.g. claude
  - split: down
    from: root                  # optional: split the ROOT pane
    size: 40
    cwd: ~/docs                 # optional: overrides the tab target
```

Split rules, in order:

1. Entry 1 splits the root pane.
2. Every later entry splits the pane created above it, like tmux.
3. `from: root` splits the root pane instead.
4. Any number of splits, `right` or `down`, unlimited repeats.

Every pane may also carry:

- `target:` same shape as a tab target; overrides the tab target for
  this pane (its cwd and `$BRANCH`). On the root pane it sets the tab's
  creation path. `cwd:` still wins over `target:`.
- `run: <command>`: runs the command in the pane (`herdr pane run`)
  after it is created. Not together with `agent:`.
- `name: <name>`: renames the pane (`herdr pane rename`). A literal or a
  `$VAR`.

`size` is the percent the new pane takes. Herdr's `--ratio` counts the
other way, so the runner inverts it. `cwd` defaults to the tab target.
The root `cwd:` also becomes the tab's creation path.

Layout vars expand as `$NAME` (see Vars). `$REPO` resolves to the main checkout of the repo you run `h` in, even
from inside a worktree. `$BRANCH` resolves to the worktree branch. `~`
expands to home. Unknown placeholders fail with a named error.

## Agents

`agent:` takes any herdr agent kind string (`pi`, `claude`, `codex`,
...). The runner never hardcodes one. Agent names follow
`<kind>-<label-slug>` and stay unique per session. If herdr rejects the
kind, the pane stays a plain shell with a warning.

## Adding a layout

Append an entry to `~/.config/herdr/layouts.yaml` (start from
`layouts.example.yaml`). Validate it by running the layout once.
The test suite covers the schema:

```
bash test.sh
```
