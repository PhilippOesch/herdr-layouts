#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FIXTURES="$SCRIPT_DIR/fixtures"
# shellcheck source=/dev/null
source "$SCRIPT_DIR/h"

FAIL=0

assert_eq() {
  local label="$1" expected="$2" actual="$3"
  if [[ "$expected" != "$actual" ]]; then
    echo "FAIL: $label (expected '$expected', got '$actual')" >&2
    FAIL=1
  else
    echo "OK: $label"
  fi
}

assert_true() {
  local label="$1"
  shift
  if "$@"; then
    echo "OK: $label"
  else
    echo "FAIL: $label (expected true, got false)" >&2
    FAIL=1
  fi
}

assert_false() {
  local label="$1"
  shift
  if "$@"; then
    echo "FAIL: $label (expected false, got true)" >&2
    FAIL=1
  else
    echo "OK: $label"
  fi
}

# assert_err_contains NEEDLE: H_ERR from the last h_validate_* call.
assert_err_contains() {
  local label="$1" needle="$2" line
  for line in "${H_ERR[@]}"; do
    [[ "$line" == *"$needle"* ]] && { echo "OK: $label"; return 0; }
  done
  echo "FAIL: $label (no error mentions '$needle': ${H_ERR[*]:-<none>})" >&2
  FAIL=1
}

# validate CONFIG NAME: runs one validation, keeps H_ERR for asserts.
validate() {
  H_ERR=()
  h_validate_layout "$1" "$2" || true
}

# ── config usability ──────────────────────────────────────────────────
assert_false "missing file is unusable"      h_config_usable "$FIXTURES/nope.yaml"
assert_false "empty config is unusable"      h_config_usable "$FIXTURES/empty.yaml"
assert_true  "valid tab config is usable"    h_config_usable "$FIXTURES/valid-tab.yaml"

# ── layout names ──────────────────────────────────────────────────────
assert_eq "names from valid-tab" "cli ide-worktree pi-quick" \
  "$(h_layout_names "$FIXTURES/valid-tab.yaml" | sort | tr '\n' ' ' | sed 's/ $//')"

# ── valid layouts pass ─────────────────────────────────────────────────
validate "$FIXTURES/valid-tab.yaml" ide-worktree
assert_true  "ide-worktree is valid" h_validate_layout "$FIXTURES/valid-tab.yaml" ide-worktree
validate "$FIXTURES/valid-tab.yaml" pi-quick
assert_true  "pi-quick is valid"    h_validate_layout "$FIXTURES/valid-tab.yaml" pi-quick
validate "$FIXTURES/valid-tab.yaml" cli
assert_true  "cli (no panes) valid" h_validate_layout "$FIXTURES/valid-tab.yaml" cli
validate "$FIXTURES/valid-workspace.yaml" daily
assert_true  "workspace layout valid" h_validate_layout "$FIXTURES/valid-workspace.yaml" daily

# ── target validation ─────────────────────────────────────────────────
validate "$FIXTURES/bad-target.yaml" svn
assert_false "bad kind rejected"      h_validate_layout "$FIXTURES/bad-target.yaml" svn
assert_err_contains "bad kind error names kind" "kind"
validate "$FIXTURES/bad-target.yaml" folder-no-path
assert_false "folder without path"    h_validate_layout "$FIXTURES/bad-target.yaml" folder-no-path
assert_err_contains "folder path error names path" "path"
validate "$FIXTURES/bad-target.yaml" worktree-no-branch
assert_false "worktree without branch" h_validate_layout "$FIXTURES/bad-target.yaml" worktree-no-branch
assert_err_contains "worktree error names branch" "branch"
validate "$FIXTURES/bad-target.yaml" worktree-empty-base-ref
assert_false "empty base_ref rejected" h_validate_layout "$FIXTURES/bad-target.yaml" worktree-empty-base-ref

# ── structure validation ──────────────────────────────────────────────
validate "$FIXTURES/bad-structure.yaml" no-structure
assert_false "no structure rejected"  h_validate_layout "$FIXTURES/bad-structure.yaml" no-structure
validate "$FIXTURES/bad-structure.yaml" both-structures
assert_false "both structures rejected" h_validate_layout "$FIXTURES/bad-structure.yaml" both-structures
validate "$FIXTURES/bad-structure.yaml" bad-placement
assert_false "bad placement rejected" h_validate_layout "$FIXTURES/bad-structure.yaml" bad-placement

# ── pane validation ───────────────────────────────────────────────────
validate "$FIXTURES/bad-panes.yaml" zero-size
assert_false "size 0 rejected"        h_validate_layout "$FIXTURES/bad-panes.yaml" zero-size
assert_err_contains "size 0 error names size" "size"
validate "$FIXTURES/bad-panes.yaml" hundred-size
assert_false "size 100 rejected"      h_validate_layout "$FIXTURES/bad-panes.yaml" hundred-size
validate "$FIXTURES/bad-panes.yaml" from-left
assert_false "from: left rejected"    h_validate_layout "$FIXTURES/bad-panes.yaml" from-left
assert_err_contains "from error names from" "from"
validate "$FIXTURES/bad-panes.yaml" split-on-root
assert_false "split on root rejected" h_validate_layout "$FIXTURES/bad-panes.yaml" split-on-root
assert_err_contains "root split error names root" "root"
validate "$FIXTURES/bad-panes.yaml" split-down-missing
assert_false "split entry without split" h_validate_layout "$FIXTURES/bad-panes.yaml" split-down-missing
validate "$FIXTURES/bad-panes.yaml" bad-split-direction
assert_false "split: up rejected"     h_validate_layout "$FIXTURES/bad-panes.yaml" bad-split-direction

# ── existing and unknown keys ──────────────────────────────────────────
validate "$FIXTURES/bad-existing.yaml" reopen
assert_false "existing: reopen rejected" h_validate_layout "$FIXTURES/bad-existing.yaml" reopen
validate "$FIXTURES/bad-unknown-key.yaml" typo-key
assert_false "unknown pane key rejected" h_validate_layout "$FIXTURES/bad-unknown-key.yaml" typo-key
assert_err_contains "typo error names szie" "szie"
validate "$FIXTURES/bad-unknown-key.yaml" layout-level
assert_false "unknown layout key rejected" h_validate_layout "$FIXTURES/bad-unknown-key.yaml" layout-level

# ── workspace validation ──────────────────────────────────────────────
validate "$FIXTURES/bad-workspace.yaml" no-name
assert_false "workspace without name"  h_validate_layout "$FIXTURES/bad-workspace.yaml" no-name
validate "$FIXTURES/bad-workspace.yaml" empty-tabs
assert_false "workspace empty tabs"    h_validate_layout "$FIXTURES/bad-workspace.yaml" empty-tabs
validate "$FIXTURES/bad-workspace.yaml" tab-unknown-key
assert_false "unknown tab key rejected" h_validate_layout "$FIXTURES/bad-workspace.yaml" tab-unknown-key

# ── schema additions: validation ───────────────────────────────────────
V="$FIXTURES/valid-new.yaml"
B="$FIXTURES/bad-new.yaml"
assert_true "pane targets, label, focus, run, name valid" h_validate_layout "$V" pane-targets
assert_true "repo, vars, when, remote, label valid" h_validate_layout "$V" repo-remote
bad() { # NAME NEEDLE: layout NAME in bad-new.yaml fails, an error names NEEDLE
  validate "$B" "$1"
  assert_false "$1 rejected" h_validate_layout "$B" "$1"
  assert_err_contains "$1 error names $2" "$2"
}
bad pane-target-bad-kind kind
bad pane-target-missing target
bad repo-empty repo
bad repo-on-folder repo
bad default-on-folder default
bad default-not-string default
bad remote-without-repo remote
bad var-bad-value maybe
bad var-unknown-key defualt
bad var-no-ask ask
bad when-undeclared when
bad when-not-var when
bad run-and-agent "mutually exclusive"
bad run-empty run
bad label-empty label
bad label-on-workspace label
bad focus-not-bool focus
bad name-empty name

# ── whole-config validation ────────────────────────────────────────────
assert_false "bad-target config invalid" h_validate_config "$FIXTURES/bad-target.yaml"
assert_true  "valid-tab config valid"     h_validate_config "$FIXTURES/valid-tab.yaml"


# ── placeholder expansion (task 2) ─────────────────────────────────────
assert_eq "expand repo and branch" "/main/.worktree/feat/x" \
  "$(h_expand '$REPO/.worktree/$BRANCH' /main feat/x)"
assert_eq "expand tilde prefix" "$HOME/docs" \
  "$(h_expand '~/docs' /main feat/x)"
assert_eq "expand leaves plain paths" "/plain/path" \
  "$(h_expand '/plain/path' /main feat/x)"
assert_eq "expand empty values" "/x/" \
  "$(h_expand '$REPO/x/$BRANCH' '' '')"
assert_false "unknown placeholder rejected" h_expand '$NOPE/x' /main feat/x
assert_err_contains "unknown error names NOPE" "NOPE"
assert_true  "dollar alone is fine" h_expand 'cost: $5' /main feat/x

# ── vars, expansion and slots (schema additions) ───────────────────────
H_VARS=([NAME]=x1 [APP]=feat/a [APPX]=long)
assert_eq "expand layout vars" "/r/x1/feat/a-long" "$(h_expand '/r/$NAME/$APP-$APPX' /main b)"
assert_eq "expand var next to text" "Review_x1" "$(h_expand 'Review_$NAME' '' '')"
assert_false "unknown var placeholder rejected" h_expand '$NOPE/x' /main b
assert_err_contains "unknown var error names NOPE" "NOPE"
H_VARS=()
assert_eq "slots: vars first, defaults, label, pane targets" \
  $'var|name\nvar|app|=\nname|layout review\nlabel|layout review tab 0\npath|layout review tab 0\nbranch|layout review tab 1 pane 0|=master' \
  "$(h_collect_slots "$FIXTURES/slots-new.yaml" review)"
assert_eq "fill: value wins" "x" "$(h_fill_slot x =master)"
assert_eq "fill: empty takes default" "master" "$(h_fill_slot '' =master)"
assert_eq "fill: empty default allowed" "" "$(h_fill_slot '' =)"
assert_false "fill: empty without default fails" h_fill_slot '' ''
assert_true  "forbid: slash found" h_forbidden "a/b" "/ "
assert_true  "forbid: space found" h_forbidden "a b" "/ "
assert_false "forbid: clean value" h_forbidden "ab" "/ "
F="$FIXTURES/slots-new.yaml"
h_fill_slots "$F" review n1 "" ws lab /tmp "" >/dev/null 2>&1
assert_eq "fill_slots: var value" "n1" "${H_VARS[NAME]}"
assert_eq "fill_slots: empty var default" "" "${H_VARS[APP]}"
assert_eq "fill_slots: branch default" "master" "$(h_slot_value branch "layout review tab 1 pane 0")"
assert_false "fill_slots: forbid rejects" h_fill_slots "$F" review "a b" "" ws lab /tmp ""
assert_false "fill_slots: empty var without default rejected" h_fill_slots "$F" review "" "" ws lab /tmp ""
H_VARS=()

# ── open slot collection (task 2) ──────────────────────────────────────
assert_eq "slots: worktree layout" "branch|layout worktree-ask" \
  "$(h_collect_slots "$FIXTURES/slots.yaml" worktree-ask)"
assert_eq "slots: folder layout" "path|layout folder-ask" \
  "$(h_collect_slots "$FIXTURES/slots.yaml" folder-ask)"
assert_eq "slots: ordered across workspace" $'name|layout multi\npath|layout multi tab 0\nbranch|layout multi tab 1' \
  "$(h_collect_slots "$FIXTURES/slots.yaml" multi)"
assert_eq "slots: none when literal" "" \
  "$(h_collect_slots "$FIXTURES/slots.yaml" no-slots)"


# ── worktree policy and repo resolution (task 3) ───────────────────────
T=$(mktemp -d)
T=$(cd "$T" && pwd -P)
git -C "$T" init -q -b main
git -C "$T" -c user.email=t@t -c user.name=t commit -q --allow-empty -m x
git -C "$T" branch docs
git -C "$T" worktree add -q "$T/.worktree/feat" -b feat

assert_eq "repo root from main" "$T" "$(cd "$T" && h_repo_root)"
assert_eq "repo root from worktree" "$T/.worktree/feat" "$(cd "$T/.worktree/feat" && h_repo_root)"
assert_eq "main checkout from main" "$T" "$(cd "$T" && h_main_checkout)"
assert_eq "main checkout from worktree" "$T" "$(cd "$T/.worktree/feat" && h_main_checkout)"
assert_eq "default branch" "main" "$(cd "$T" && h_default_branch)"

assert_eq "existing worktree opens" "open" \
  "$(h_worktree_action feat "$T/.worktree/feat" open "$T")"
assert_false "existing worktree with error policy fails" \
  h_worktree_action feat "$T/.worktree/feat" error "$T"
assert_err_contains "error policy names the path" ".worktree/feat"
assert_eq "existing branch creates worktree" "create" \
  "$(h_worktree_action docs "$T/.worktree/docs" open "$T")"
assert_eq "new branch creates new" "create-new" \
  "$(h_worktree_action fresh "$T/.worktree/fresh" open "$T")"

assert_eq "base_ref ask stays ask" "ask" "$(h_base_ref ask abc main)"
assert_eq "base_ref current resolves" "abc" "$(h_base_ref current abc main)"
assert_eq "base_ref default resolves" "main" "$(h_base_ref default abc main)"
assert_eq "base_ref literal passes through" "v1.2" "$(h_base_ref v1.2 abc main)"

assert_eq "default worktree path" "$T/.worktree/feat" \
  "$(h_worktree_path feat "$T" '')"
assert_eq "explicit worktree path expands" "/tmp/w/feat" \
  "$(h_worktree_path feat "$T" '/tmp/w/$BRANCH')"

assert_true  "exclude guard inside repo worktrees" h_needs_exclude "$T/.worktree/x" "$T"
assert_false "exclude guard skips outside paths" h_needs_exclude "$HOME/w/x" "$T"

rm -rf "$T"


# ── repo targets (schema additions) ─────────────────────────────────────
G=(-c user.email=t@t -c user.name=t)
T=$(mktemp -d); T=$(cd "$T" && pwd -P)
git -C "$T" init -q -b master origin
git "${G[@]}" -C "$T/origin" commit -q --allow-empty -m x
git -C "$T/origin" branch local-feat
git clone -q --bare "$T/origin" "$T/bare"
# like the real bare repos: a fetch refspec, so --track works
git -C "$T/bare" config remote.origin.fetch "+refs/heads/*:refs/remotes/origin/*"
git -C "$T/bare" worktree add -q "$T/bare/master" master
git -C "$T/origin" branch remote-only
RT="$FIXTURES/repo-targets.yaml"
H_VARS=([R]="$T/bare" [B]="")
rt() { # LAYOUT BRANCH: resolve the layout target with BRANCH as slot value
  h_resolve_target "$RT" ".layouts[\"$1\"].target" "$2" "" 2>/dev/null
}
rt lookup master
assert_eq "lookup finds checked-out branch" "open $T/bare/master" "$H_T_ACTION $H_T_PATH"
assert_false "lookup only: no worktree, no path -> error" rt lookup local-feat
H_ERR=(); h_resolve_target "$RT" '.layouts["lookup"].target' local-feat "" 2>/dev/null || true
assert_err_contains "lookup error names the branch" "local-feat"
rt review master
assert_eq "lookup wins over path" "open $T/bare/master" "$H_T_ACTION $H_T_PATH"
rt review local-feat
assert_eq "local branch creates at path" "create $T/bare/review false" "$H_T_ACTION $H_T_PATH $H_T_TRACK"
H_ERR=(); h_resolve_target "$RT" '.layouts["review"].target' nowhere "" 2>/dev/null || true
assert_err_contains "missing on origin is a named error" "not found locally or on origin"
rt review remote-only
assert_eq "remote branch fetched and tracked" "create-new origin/remote-only true" "$H_T_ACTION $H_T_BASE $H_T_TRACK"
h_exec_git_worktree "$H_T_REPO" "$H_T_BRANCH" "$H_T_BASE" "$H_T_PATH" "$H_T_TRACK"
assert_eq "new branch tracks origin" "origin/remote-only" \
  "$(git -C "$T/bare/review" rev-parse --abbrev-ref '@{upstream}')"
rt review remote-only
assert_eq "existing worktree is found afterwards" "open $T/bare/review" "$H_T_ACTION $H_T_PATH"
assert_eq "existing: error refuses a taken path" "already exists" \
  "$(h_resolve_target "$RT" '.layouts["review"].target' local-feat "" 2>&1 | grep -o 'already exists')"
H_ERR=(); h_resolve_target "$RT" '.layouts["no-default"].target' "" "" 2>/dev/null || true
assert_err_contains "empty branch without default is an error" "no 'default'"
rt var-default ""
assert_eq "empty var branch takes default" "master" "$H_T_BRANCH"
H_VARS=()
rm -rf "$T"

# ── resolve-then-create plan (schema additions) ────────────────────────
T=$(mktemp -d); T=$(cd "$T" && pwd -P)
git -C "$T" init -q -b master origin
git "${G[@]}" -C "$T/origin" commit -q --allow-empty -m x
git -C "$T/origin" branch local-feat
git -C "$T/origin" branch feat2
git clone -q --bare "$T/origin" "$T/bare"
git -C "$T/bare" worktree add -q "$T/bare/master" master
PF="$FIXTURES/plan.yaml"
H_REPO=""
h_fill_slots "$PF" plan-review "$T" n1 "" 2>/dev/null
h_plan_layout "$PF" plan-review 2>/dev/null
assert_eq "plan: empty when var skips the tab" "2 agent cli" "$P_N ${P_LABEL[*]}"
assert_eq "plan: workspace name from var" "Review_n1" "$P_WSNAME"
assert_eq "plan: root pane target sets the tab cwd" "$T/bare/master" "${P_CWD[1]}"
assert_eq "plan: pane target sets the split cwd" "$T/bare/master" "${P_PCWD[1,1]}"
assert_eq "plan: pane names expand vars" "app a-n1" "${P_PNAME[1,0]} ${P_PNAME[1,1]}"
assert_eq "plan: lookup creates nothing" "0" "${#P_GIT[@]}"
h_fill_slots "$PF" plan-review "$T" n1 local-feat 2>/dev/null
h_plan_layout "$PF" plan-review 2>/dev/null
assert_eq "plan: set when var keeps the tab" "3 agent cli app" "$P_N ${P_LABEL[*]}"
assert_eq "plan: new worktree path" "$T/bare/n1 $T/bare/n1" "${P_CWD[1]} ${P_CWD[2]}"
assert_eq "plan: run command" "nvim" "${P_PRUN[2,0]}"
assert_eq "plan: same worktree is created once" "1" "${#P_GIT[@]}"
assert_false "plan: nothing created before the run" test -e "$T/bare/n1"
h_fill_slots "$PF" collide "$T" 2>/dev/null
assert_false "plan: two targets creating one path rejected" h_plan_layout "$PF" collide
assert_eq "plan: collision is named" "same path" \
  "$(h_plan_layout "$PF" collide 2>&1 | grep -o 'same path')"
assert_false "repo-only layout needs no git" h_layout_needs_git "$PF" plan-review
assert_true  "worktree without repo needs git" h_layout_needs_git "$FIXTURES/valid-tab.yaml" ide-worktree
TABS_JSON=$(cat "$FIXTURES/json-tabs.json")
assert_true  "existing tab label detected" h_label_taken cli "$TABS_JSON" tabs
assert_false "free tab label not detected" h_label_taken other "$TABS_JSON" tabs
H_VARS=()
rm -rf "$T"

# ── command construction (task 4) ──────────────────────────────────────
assert_eq "size 30 -> ratio 0.7" "0.7" "$(h_ratio 30)"
assert_eq "size 33 -> ratio 0.67" "0.67" "$(h_ratio 33)"
assert_eq "size 5 -> ratio 0.95" "0.95" "$(h_ratio 5)"
assert_eq "size 40 -> ratio 0.6" "0.6" "$(h_ratio 40)"

h_args_workspace_create "/w" "lab"
assert_eq "workspace create args" "workspace create --cwd /w --label lab --focus" "${H_ARGS[*]}"
h_args_tab_create "" "/w" "lab"
assert_eq "tab create args" "tab create --cwd /w --label lab --focus" "${H_ARGS[*]}"
h_args_tab_create "wW" "/w" "lab"
assert_eq "tab create in workspace" "tab create --workspace wW --cwd /w --label lab --focus" "${H_ARGS[*]}"
h_args_worktree_create "/r" "feat" "main" "/p" "lab"
assert_eq "worktree create args" \
  "worktree create --cwd /r --branch feat --base main --path /p --label lab --focus --trust-repository" "${H_ARGS[*]}"
h_args_worktree_open "/r" "/p" "lab"
assert_eq "worktree open args" \
  "worktree open --cwd /r --path /p --label lab --focus --trust-repository" "${H_ARGS[*]}"
h_args_pane_split "pR" right "/w" "0.7"
assert_eq "split args with ratio" "pane split pR --direction right --cwd /w --ratio 0.7" "${H_ARGS[*]}"
h_args_pane_split "pR" down "/w" ""
assert_eq "split args without ratio" "pane split pR --direction down --cwd /w" "${H_ARGS[*]}"
H_FOCUS=--no-focus
h_args_tab_create "" "/w" "lab"
assert_eq "focus false: tab create" "tab create --cwd /w --label lab --no-focus" "${H_ARGS[*]}"
h_args_pane_split "pR" down "/w" ""
assert_eq "focus false: split" "pane split pR --direction down --cwd /w --no-focus" "${H_ARGS[*]}"
H_FOCUS=--focus
h_args_agent_start "pi-x" "claude" "pS"
assert_eq "agent start args" "agent start pi-x --kind claude --pane pS" "${H_ARGS[*]}"

assert_eq "agent name from label" "pi-my-layout" "$(h_agent_name "My Layout!" pi)"
assert_eq "agent name long kind" "claude-gamegarage-fun" "$(h_agent_name "GameGarage Fun" claude)"

CREATE_JSON=$(cat "$FIXTURES/json-create.json")
SPLIT_JSON=$(cat "$FIXTURES/json-split.json")
AGENTS_JSON=$(cat "$FIXTURES/json-agents.json")
assert_eq "root pane from create json" "pR" "$(h_json_root_pane "$CREATE_JSON")"
assert_eq "pane from split json" "pS" "$(h_json_pane "$SPLIT_JSON")"
assert_eq "workspace id from create json" "wW" "$(h_json_workspace_id "$CREATE_JSON")"
assert_true  "taken agent detected"  h_agent_taken "pi-y" "$AGENTS_JSON"
assert_false "free agent not detected" h_agent_taken "pi-z" "$AGENTS_JSON"


# ── picker rendering (task 5) ─────────────────────────────────────────
assert_eq "picker lines in document order" $'ide-worktree\tIDE panes in a fresh worktree\npi-quick\tSingle pi agent pane\ncli\t' \
  "$(h_picker_lines "$FIXTURES/valid-tab.yaml")"
assert_eq "numbered list format" $'1) ide-worktree — IDE panes in a fresh worktree\n2) pi-quick — Single pi agent pane\n3) cli' \
  "$(h_numbered_list "$FIXTURES/valid-tab.yaml")"


# ── folder prompt fallback (task 5 addition) ───────────────────────────
# Headless runs have no tty, so h_ask_dir must fall back to read -e.
assert_eq "h_ask_dir reads piped path" "/tmp" \
  "$(printf '/tmp\n' | h_ask_dir "test label")"

# ── summary ───────────────────────────────────────────────────────────
if [[ "$FAIL" -eq 0 ]]; then
  echo "All h layout tests passed."
else
  echo "h layout tests FAILED." >&2
fi
exit "$FAIL"
