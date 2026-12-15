#!/usr/bin/env bash
#
# h — config-driven herdr session runner.
# Layouts live in ~/.config/herdr/layouts.yaml (see README.md).
#
set -euo pipefail

# h needs bash >= 4 (declare -gA, ${var^^}). Fail fast with a clear hint.
if (( BASH_VERSINFO[0] < 4 )); then
  echo "h: bash >= 4 is required; this is bash $BASH_VERSION." >&2
  echo "h: on macOS /bin/bash is 3.2. Install a newer one: brew install bash" >&2
  exit 1
fi

H_CONFIG="${H_LAYOUTS_CONFIG:-$HOME/.config/herdr/layouts.yaml}"

# ──────────────────────────────────────────────────────────────────────
# Pure helpers. No prompts, no herdr calls, no exit. Testable by sourcing.
# ──────────────────────────────────────────────────────────────────────

# h_get EXPR FILE prints one yq value. Absent nodes print "null".
h_get() {
  yq eval "$1" "$2"
}

# h_has EXPR FILE: true when the node exists.
h_has() {
  [[ "$(h_get "$1 | tag" "$2")" != "!!null" ]]
}

# h_layout_names FILE prints every layout name, one per line.
h_layout_names() {
  h_get '.layouts | keys | .[]' "$1"
}

# h_config_usable FILE: true when the file exists and holds a layout.
h_config_usable() {
  [[ -f "$1" && -s "$1" ]] || return 1
  local count
  count=$(h_get '.layouts | length' "$1")
  [[ "$count" =~ ^[0-9]+$ ]] && (( count > 0 ))
}


# H_VARS maps uppercase layout var names to their filled values.
declare -gA H_VARS=()

# h_expand STRING REPO BRANCH prints the expanded string.
# $REPO, $BRANCH, layout vars ($NAME, from H_VARS) and a leading ~ are
# replaced. Unknown $NAMES are errors.
h_expand() {
  local s="$1" repo="$2" branch="$3" out="" tok name val
  while [[ "$s" =~ \$([A-Za-z_][A-Za-z0-9_]*) ]]; do
    tok="${BASH_REMATCH[0]}"; name="${BASH_REMATCH[1]}"
    case "$name" in
      REPO) val="$repo" ;;
      BRANCH) val="$branch" ;;
      *)
        if [[ -n "${H_VARS[$name]+x}" ]]; then
          val="${H_VARS[$name]}"
        else
          h_err "unknown placeholder '$tok' (known: \$REPO, \$BRANCH${H_VARS[*]+, layout vars})"
          return 1
        fi
        ;;
    esac
    out+="${s%%"$tok"*}$val"
    s="${s#*"$tok"}"
  done
  out+="$s"
  if [[ "$out" == "~"* ]]; then
    out="$HOME${out:1}"
  fi
  printf '%s' "$out"
}

# h_collect_slots FILE NAME prints open slots, one per line, in order.
# A slot is any field set to the literal string "ask", plus every layout
# var (first, in declaration order). Format: field|label, or
# field|label|=DEFAULT when an empty answer takes DEFAULT.
# base_ref "ask" is a runtime question, not a slot, and is never listed.
h_collect_slots() {
  local file="$1" name="$2" i count value key
  local base=".layouts[\"$name\"]"
  while IFS= read -r key; do
    [[ -z "$key" ]] && continue
    if h_has "$base.vars[\"$key\"].default" "$file"; then
      printf 'var|%s|=%s\n' "$key" "$(h_get "$base.vars[\"$key\"].default" "$file")"
    else
      printf 'var|%s\n' "$key"
    fi
  done < <(h_get "$base.vars // {} | keys | .[]" "$file")
  if h_has "$base.workspace" "$file"; then
    value=$(h_get "$base.workspace.name" "$file")
    if [[ "$value" == "ask" ]]; then
      printf 'name|layout %s\n' "$name"
    fi
    count=$(h_get "$base.workspace.tabs | length" "$file")
    for ((i = 0; i < count; i++)); do
      h_collect_tab_slots "$file" "$base.workspace.tabs[$i]" "layout $name tab $i"
    done
  else
    h_collect_tab_slots "$file" "$base" "layout $name"
  fi
  return 0
}

# h_collect_tab_slots FILE TAB_PATH LABEL prints the slots of one tab:
# label, tab target, then pane targets.
h_collect_tab_slots() {
  local file="$1" tpath="$2" label="$3" j count
  if [[ "$(h_get "$tpath.label" "$file")" == "ask" ]]; then
    printf 'label|%s\n' "$label"
  fi
  h_collect_target_slots "$file" "$tpath.target" "$label"
  count=$(h_get "$tpath.panes | length" "$file")
  [[ "$count" =~ ^[0-9]+$ ]] || return 0
  for ((j = 0; j < count; j++)); do
    h_collect_target_slots "$file" "$tpath.panes[$j].target" "$label pane $j"
  done
}

# h_collect_target_slots FILE TARGET_PATH LABEL prints the slot of one
# target, if any.
h_collect_target_slots() {
  local file="$1" tp="$2" label="$3" kind
  kind=$(h_get "$tp.kind" "$file")
  if [[ "$kind" == "folder" && "$(h_get "$tp.path" "$file")" == "ask" ]]; then
    printf 'path|%s\n' "$label"
  elif [[ "$kind" == "worktree" && "$(h_get "$tp.branch" "$file")" == "ask" ]]; then
    if h_has "$tp.default" "$file"; then
      printf 'branch|%s|=%s\n' "$label" "$(h_get "$tp.default" "$file")"
    else
      printf 'branch|%s\n' "$label"
    fi
  fi
  return 0
}

# h_fill_slot VALUE DEFAULT_MARKER prints the final value of one slot.
# An empty VALUE takes the default (marker "=DEFAULT"); without a
# default it is an error.
h_fill_slot() {
  local value="$1" marker="$2"
  if [[ -z "$value" ]]; then
    if [[ "$marker" != "="* ]]; then
      return 1
    fi
    value="${marker#=}"
  fi
  printf '%s' "$value"
}

# h_forbidden VALUE CHARS: true when VALUE contains any char of CHARS.
h_forbidden() {
  local value="$1" chars="$2" i
  for ((i = 0; i < ${#chars}; i++)); do
    [[ "$value" == *"${chars:i:1}"* ]] && return 0
  done
  return 1
}


# h_repo_root prints the toplevel of the current checkout.
# Works from the main checkout and from any worktree.
h_repo_root() {
  git rev-parse --show-toplevel 2>/dev/null
}

# h_main_checkout prints the main checkout root from any checkout.
# Inside a worktree, git-common-dir points at the main .git directory.
h_main_checkout() {
  local gitdir
  gitdir=$(git rev-parse --path-format=absolute --git-common-dir 2>/dev/null) \
    || return 1
  dirname "$gitdir"
}

# h_default_branch prints the repo default branch.
# Prefers origin/HEAD, then a local main or master, then main.
h_default_branch() {
  local def
  def=$(git symbolic-ref --short refs/remotes/origin/HEAD 2>/dev/null || true)
  if [[ -n "$def" ]]; then printf '%s' "$def"; return 0; fi
  if git show-ref --verify --quiet refs/heads/main 2>/dev/null; then
    printf 'main'; return 0
  fi
  if git show-ref --verify --quiet refs/heads/master 2>/dev/null; then
    printf 'master'; return 0
  fi
  printf 'main'
}

# h_worktree_action BRANCH TARGET POLICY REPO prints how to proceed.
# open: the worktree exists on disk, open it.
# create: the branch exists, create a worktree for it.
# create-new: the branch is missing, create branch and worktree.
# POLICY error plus an existing worktree is a named error.
h_worktree_action() {
  local branch="$1" target="$2" policy="$3" repo="$4"
  if [[ -e "$target" ]]; then
    case "$policy" in
      open) printf 'open'; return 0 ;;
      error)
        h_err "worktree path already exists: $target (policy: error)"
        return 1
        ;;
    esac
  fi
  if git -C "$repo" show-ref --verify --quiet "refs/heads/$branch" 2>/dev/null; then
    printf 'create'
  else
    printf 'create-new'
  fi
}

# h_base_ref POLICY CURRENT DEFAULT prints the base ref for new branches.
# ask stays ask and becomes a runtime question. Anything else is a literal.
h_base_ref() {
  local policy="$1" current="$2" default="$3"
  case "$policy" in
    ask) printf 'ask' ;;
    current) printf '%s' "$current" ;;
    default) printf '%s' "$default" ;;
    *) printf '%s' "$policy" ;;
  esac
}

# h_worktree_path BRANCH REPO EXPLICIT prints the worktree location.
# Without an explicit path the location is REPO/.worktree/BRANCH.
h_worktree_path() {
  local branch="$1" repo="$2" explicit="${3:-}"
  if [[ -n "$explicit" ]]; then
    h_expand "$explicit" "$repo" "$branch"
  else
    printf '%s/.worktree/%s' "$repo" "$branch"
  fi
}

# h_needs_exclude TARGET REPO: true when TARGET sits under REPO/.worktree.
h_needs_exclude() {
  [[ "$1" == "$2/.worktree/"* ]]
}


# ── command construction. Builders set H_ARGS; callers run herdr with it.

# h_ratio SIZE prints the --ratio value for a split. SIZE is the percent
# the NEW pane takes. herdr --ratio is the fraction the ORIGINAL pane
# keeps, so the value is inverted: size 30 prints 0.7.
h_ratio() {
  awk -v pct="$1" 'BEGIN { printf "%g", (100 - pct) / 100 }'
}

# h_args_workspace_create CWD LABEL
h_args_workspace_create() {
  local cwd="$1" label="$2"
  H_ARGS=(workspace create --cwd "$cwd" --label "$label" "${H_FOCUS:---focus}")
}

# h_args_tab_create WORKSPACE CWD LABEL. Empty WORKSPACE means the
# current workspace.
h_args_tab_create() {
  local ws="${1:-}" cwd="$2" label="$3"
  if [[ -n "$ws" ]]; then
    H_ARGS=(tab create --workspace "$ws" --cwd "$cwd" --label "$label" "${H_FOCUS:---focus}")
  else
    H_ARGS=(tab create --cwd "$cwd" --label "$label" "${H_FOCUS:---focus}")
  fi
}

# h_args_worktree_create REPO BRANCH BASE PATH LABEL. Empty BASE omits
# --base, for branches that already exist.
h_args_worktree_create() {
  local repo="$1" branch="$2" base="$3" path="$4" label="$5"
  if [[ -n "$base" ]]; then
    H_ARGS=(worktree create --cwd "$repo" --branch "$branch" --base "$base" \
      --path "$path" --label "$label" "${H_FOCUS:---focus}" --trust-repository)
  else
    H_ARGS=(worktree create --cwd "$repo" --branch "$branch" \
      --path "$path" --label "$label" "${H_FOCUS:---focus}" --trust-repository)
  fi
}

# h_args_worktree_open REPO PATH LABEL
h_args_worktree_open() {
  local repo="$1" path="$2" label="$3"
  H_ARGS=(worktree open --cwd "$repo" --path "$path" --label "$label" \
    "${H_FOCUS:---focus}" --trust-repository)
}

# h_args_pane_split PANE DIRECTION CWD RATIO. Empty RATIO omits --ratio.
h_args_pane_split() {
  local pane="$1" direction="$2" cwd="$3" ratio="${4:-}"
  H_ARGS=(pane split "$pane" --direction "$direction" --cwd "$cwd")
  if [[ -n "$ratio" ]]; then
    H_ARGS+=(--ratio "$ratio")
  fi
  if [[ "${H_FOCUS:-}" == "--no-focus" ]]; then
    H_ARGS+=(--no-focus)
  fi
}

# h_args_agent_start NAME KIND PANE
h_args_agent_start() {
  local name="$1" kind="$2" pane="$3"
  H_ARGS=(agent start "$name" --kind "$kind" --pane "$pane")
}

# h_agent_name LABEL KIND prints KIND plus a slug of LABEL.
h_agent_name() {
  local label="$1" kind="$2" slug
  slug=$(printf '%s' "$label" \
    | tr '[:upper:]' '[:lower:]' \
    | sed -E 's/[^a-z0-9_-]/-/g' | cut -c1-26 | sed -E 's/^-+//; s/-+$//')
  printf '%s-%s' "$kind" "$slug"
}

# h_json_root_pane JSON prints the root pane id of a create result.
h_json_root_pane() {
  printf '%s' "$1" | jq -r '.result.root_pane.pane_id // empty'
}

# h_json_pane JSON prints the pane id of a split result.
h_json_pane() {
  printf '%s' "$1" | jq -r '.result.pane.pane_id // empty'
}

# h_json_workspace_id JSON prints the workspace id of a create result.
h_json_workspace_id() {
  printf '%s' "$1" | jq -r '.result.workspace.workspace_id // empty'
}

# h_json_tab_id JSON prints the tab id of a create result.
h_json_tab_id() {
  printf '%s' "$1" | jq -r '.result.tab.tab_id // empty'
}

# h_label_taken LABEL JSON LIST: true when an item of .result.LIST in
# a herdr list result carries LABEL.
h_label_taken() {
  printf '%s' "$2" | jq -e --arg l "$1" --arg k "$3" \
    '[.result[$k][]? | select(.label == $l)] | length > 0' >/dev/null
}

# h_agent_taken NAME JSON: true when an agent with NAME already runs.
h_agent_taken() {
  printf '%s' "$2" | jq -e --arg n "$1" '.result.agents[]?.name == $n' >/dev/null
}


# ── picker and prompts.

# h_picker_lines FILE prints "name<TAB>description" per layout, in
# config order. Missing descriptions stay empty.
h_picker_lines() {
  local file="$1" n desc
  while IFS= read -r n; do
    [[ -z "$n" ]] && continue
    desc=$(h_get ".layouts[\"$n\"].description" "$file")
    [[ "$desc" == "null" ]] && desc=""
    printf '%s\t%s\n' "$n" "$desc"
  done < <(h_layout_names "$file")
  return 0
}

# h_numbered_list FILE prints "N) name — description" lines.
h_numbered_list() {
  local file="$1" i=0 line name desc
  while IFS= read -r line; do
    [[ -z "$line" ]] && continue
    name="${line%%$'\t'*}"
    desc="${line#*$'\t'}"
    i=$((i + 1))
    if [[ -n "$desc" ]]; then
      printf '%s) %s — %s\n' "$i" "$name" "$desc"
    else
      printf '%s) %s\n' "$i" "$name"
    fi
  done < <(h_picker_lines "$file")
  return 0
}

# h_layout_count FILE prints the number of layouts.
h_layout_count() {
  h_layout_names "$1" | grep -c .
}

# h_pick_layout FILE prints the chosen layout name. fzf when a terminal
# is attached, a numbered list otherwise. Cancel returns 1.
h_pick_layout() {
  local file="$1" choice name count
  if command -v fzf >/dev/null 2>&1 && [[ -t 0 ]]; then
    choice=$(h_picker_lines "$file" \
      | fzf --prompt 'h: layout> ' --height 40% --tabstop 20 2>/dev/null) || \
      return 1
    name="${choice%%$'\t'*}"
  else
    h_numbered_list "$file" >&2
    count=$(h_layout_count "$file")
    printf 'h: pick a layout (1-%s): ' "$count" >&2
    read -r choice || return 1
    [[ "$choice" =~ ^[0-9]+$ ]] || return 1
    name=$(h_picker_lines "$file" | sed -n "${choice}p" | cut -f1)
  fi
  [[ -n "$name" ]] || return 1
  printf '%s' "$name"
}

# h_ask_dir LABEL asks for a directory with zsh cd-style completion.
# The prompt runs in an interactive zsh, so .zshrc zstyles apply: colors,
# menus, directories only, trailing slashes. Falls back to plain
# Readline when zsh or a terminal is unavailable.
h_ask_dir() {
  local label="$1" tmp out rc=1
  if command -v zsh >/dev/null 2>&1 && [[ -t 0 ]] && [[ -t 2 ]]; then
    tmp=$(mktemp)
    H_DIR_OUT="$tmp" H_DIR_PROMPT="h: folder path for $label: " \
      zsh -i -c '
        () {
          local p=""
          # A custom curcontext scopes the completer to this prompt only.
          # Global zstyles still apply, so TAB looks like cd completion.
          local curcontext=h_dir:::
          _h_dir() { _files -/ }
          zstyle ":completion:h_dir:*" completer _h_dir
          autoload -Uz compinit
          compinit -C 2>/dev/null || compinit 2>/dev/null || true
          vared -p "$H_DIR_PROMPT" p || return 1
          print -r -- "$p" > "$H_DIR_OUT"
        }
      ' < /dev/tty > /dev/tty 2>&1
    out=$(cat "$tmp" 2>/dev/null || true)
    rm -f "$tmp"
    if [[ -n "$out" ]]; then
      printf '%s' "$out"
      return 0
    fi
    return 1
  fi
  printf 'h: folder path for %s: ' "$label" >&2
  local value
  read -e -r value || return 1
  [[ -n "$value" ]] || return 1
  printf '%s' "$value"
  return 0
}

# h_ask_slot FIELD LABEL [MARKER] prints a value for one open slot.
# Empty input fails, unless MARKER ("=DEFAULT") allows it: then it
# prints nothing and the caller applies the default. A folder path must
# exist. EOF fails the layout.
h_ask_slot() {
  local field="$1" label="$2" marker="${3:-}" value hint=""
  if [[ "$marker" == "="* ]]; then hint=" [${marker#=}]"; [[ "$hint" == " []" ]] && hint=" [none]"; fi
  while :; do
    if [[ "$field" == "path" ]]; then
      value=$(h_ask_dir "$label") || return 1
    else
      case "$field" in
        branch) printf 'h: branch name for %s%s: ' "$label" "$hint" >&2 ;;
        name) printf 'h: workspace name for %s: ' "$label" >&2 ;;
        label) printf 'h: tab label for %s: ' "$label" >&2 ;;
        var) printf 'h: %s%s: ' "$label" "$hint" >&2 ;;
        *) printf 'h: value for %s (%s): ' "$field" "$label" >&2 ;;
      esac
      read -r value || return 1
    fi
    if [[ -z "${value:-}" && "$marker" == "="* ]]; then
      return 0
    fi
    if [[ -z "${value:-}" ]]; then
      echo "h: no value given for '$field' ($label)" >&2
      return 1
    fi
    if [[ "$field" == "path" ]]; then
      value=${value/#\~/$HOME}
      if [[ ! -d "$value" ]]; then
        echo "h: folder not found: $value" >&2
        continue
      fi
    fi
    printf '%s' "$value"
    return 0
  done
}

# h_err TEXT records one validation error.
h_err() {
  H_ERR+=("$1")
  echo "h: $1" >&2
}

# h_check_keys FILE PATH ALLOWED...: unknown keys under PATH are errors.
# ALLOWED is a space-separated list. LABEL prefixes each error.
h_check_keys() {
  local file="$1" path="$2" allowed="$3" label="$4" key
  while IFS= read -r key; do
    [[ -z "$key" ]] && continue
    [[ " $allowed " == *" $key "* ]] || \
      h_err "$label: unknown field '$key' (allowed: $allowed)"
  done < <(h_get "$path | keys | .[]" "$file")
}

# h_validate_target FILE PATH LABEL validates one target node.
h_validate_target() {
  local file="$1" path="$2" label="$3" kind value key
  h_check_keys "$file" "$path" "kind path branch base_ref existing repo default" "$label"

  kind=$(h_get "$path.kind" "$file")
  case "$kind" in
    folder)
      value=$(h_get "$path.path" "$file")
      [[ -n "$value" && "$value" != "null" ]] || \
        h_err "$label: folder target needs a 'path'"
      for key in repo default; do
        if h_has "$path.$key" "$file"; then
          h_err "$label: '$key' only applies to worktree targets"
        fi
      done
      ;;
    worktree)
      value=$(h_get "$path.branch" "$file")
      [[ -n "$value" && "$value" != "null" ]] || \
        h_err "$label: worktree target needs a 'branch'"
      if h_has "$path.base_ref" "$file"; then
        value=$(h_get "$path.base_ref" "$file")
        [[ -n "$value" ]] || h_err "$label: 'base_ref' must not be empty"
        if [[ "$value" == "remote" ]] && ! h_has "$path.repo" "$file"; then
          h_err "$label: 'base_ref: remote' needs a 'repo'"
        fi
      fi
      if h_has "$path.existing" "$file"; then
        value=$(h_get "$path.existing" "$file")
        case "$value" in open|error) ;; *)
          h_err "$label: 'existing' must be open or error, got '$value'" ;;
        esac
      fi
      for key in path repo; do
        if h_has "$path.$key" "$file"; then
          value=$(h_get "$path.$key" "$file")
          [[ -n "$value" ]] || h_err "$label: '$key' must not be empty"
        fi
      done
      if h_has "$path.default" "$file"; then
        [[ "$(h_get "$path.default | tag" "$file")" == "!!str" ]] || \
          h_err "$label: 'default' must be a string"
      fi
      ;;
    *)
      h_err "$label: 'kind' must be folder or worktree, got '${kind:-<missing>}'"
      ;;
  esac
}

# h_check_nonempty FILE PATH LABEL KEY...: each present KEY must be a
# non-empty value.
h_check_nonempty() {
  local file="$1" path="$2" label="$3" key value
  shift 3
  for key in "$@"; do
    if h_has "$path.$key" "$file"; then
      value=$(h_get "$path.$key" "$file")
      [[ -n "$value" ]] || h_err "$label: '$key' must not be empty"
    fi
  done
}

# h_targets_complete FILE TAB_PATH: true when the tab has a target or
# every pane carries one.
h_targets_complete() {
  local file="$1" tpath="$2" i count
  h_has "$tpath.target" "$file" && return 0
  h_has "$tpath.panes" "$file" || return 1
  count=$(h_get "$tpath.panes | length" "$file")
  [[ "$count" =~ ^[0-9]+$ ]] && (( count > 0 )) || return 1
  for ((i = 0; i < count; i++)); do
    h_has "$tpath.panes[$i].target" "$file" || return 1
  done
}

# h_validate_vars FILE BASE LABEL validates the layout 'vars' map.
h_validate_vars() {
  local file="$1" base="$2" label="$3" key vpath value
  h_has "$base.vars" "$file" || return 0
  [[ "$(h_get "$base.vars | tag" "$file")" == "!!map" ]] || {
    h_err "$label: 'vars' must be a map"
    return 0
  }
  while IFS= read -r key; do
    [[ -z "$key" ]] && continue
    vpath="$base.vars[\"$key\"]"
    [[ "$key" =~ ^[A-Za-z_][A-Za-z0-9_]*$ ]] || \
      h_err "$label: invalid var name '$key'"
    case "$(h_get "$vpath | tag" "$file")" in
      '!!str')
        value=$(h_get "$vpath" "$file")
        [[ "$value" == "ask" ]] || \
          h_err "$label var $key: must be ask or a map, got '$value'"
        ;;
      '!!map')
        h_check_keys "$file" "$vpath" "ask default forbid" "$label var $key"
        [[ "$(h_get "$vpath.ask" "$file")" == "true" ]] || \
          h_err "$label var $key: needs 'ask: true'"
        if h_has "$vpath.default" "$file"; then
          [[ "$(h_get "$vpath.default | tag" "$file")" == "!!str" ]] || \
            h_err "$label var $key: 'default' must be a string"
        fi
        h_check_nonempty "$file" "$vpath" "$label var $key" forbid
        ;;
      *) h_err "$label var $key: must be ask or a map" ;;
    esac
  done < <(h_get "$base.vars | keys | .[]" "$file")
}

# h_var_declared FILE BASE NAME: true when the layout declares a var
# whose uppercase form is NAME.
h_var_declared() {
  local file="$1" base="$2" name="$3" key
  while IFS= read -r key; do
    [[ -n "$key" && "${key^^}" == "$name" ]] && return 0
  done < <(h_get "$base.vars // {} | keys | .[]" "$file")
  return 1
}

# h_validate_when FILE BASE TAB_PATH LABEL: 'when' must name one
# declared var, like "$NAME".
h_validate_when() {
  local file="$1" base="$2" tpath="$3" label="$4" value
  h_has "$tpath.when" "$file" || return 0
  value=$(h_get "$tpath.when" "$file")
  if [[ "$value" =~ ^\$([A-Za-z_][A-Za-z0-9_]*)$ ]] && \
    h_var_declared "$file" "$base" "${BASH_REMATCH[1]}"; then
    return 0
  fi
  h_err "$label: 'when' must be a declared var like \"\$NAME\", got '$value'"
}

# h_validate_panes FILE PATH LABEL validates one panes list.
h_validate_panes() {
  local file="$1" path="$2" label="$3" i count key value split
  h_has "$path" "$file" || return 0

  [[ "$(h_get "$path | tag" "$file")" == "!!seq" ]] || {
    h_err "$label: 'panes' must be a list"
    return 0
  }
  count=$(h_get "$path | length" "$file")
  (( count >= 1 )) || { h_err "$label: 'panes' must not be empty"; return 0; }

  for ((i = 0; i < count; i++)); do
    local pane_label="$label pane $i"
    if (( i == 0 )); then
      h_check_keys "$file" "$path[$i]" "agent cwd target run name" "$pane_label"
      if h_has "$path[$i].split" "$file"; then
        h_err "$pane_label: the root pane must not carry 'split'"
      fi
    else
      h_check_keys "$file" "$path[$i]" "split from size agent cwd target run name" "$pane_label"
      split=$(h_get "$path[$i].split" "$file")
      case "$split" in
        right|down) ;;
        *) h_err "$pane_label: 'split' must be right or down, got '${split:-<missing>}'" ;;
      esac
      if h_has "$path[$i].from" "$file"; then
        value=$(h_get "$path[$i].from" "$file")
        [[ "$value" == "root" ]] || \
          h_err "$pane_label: 'from' must be root, got '$value'"
      fi
      if h_has "$path[$i].size" "$file"; then
        if [[ "$(h_get "$path[$i].size | tag" "$file")" == "!!int" ]]; then
          [[ "$(h_get "$path[$i].size >= 1 and $path[$i].size <= 99" "$file")" == "true" ]] || \
            h_err "$pane_label: 'size' must be 1 to 99"
        else
          h_err "$pane_label: 'size' must be a whole number"
        fi
      fi
    fi
    h_check_nonempty "$file" "$path[$i]" "$pane_label" agent cwd run name
    if h_has "$path[$i].run" "$file" && h_has "$path[$i].agent" "$file"; then
      h_err "$pane_label: 'run' and 'agent' are mutually exclusive"
    fi
    if h_has "$path[$i].target" "$file"; then
      h_validate_target "$file" "$path[$i].target" "$pane_label"
    fi
  done
}

# h_validate_layout FILE NAME fills H_ERR and returns 1 on any error.
h_validate_layout() {
  local file="$1" name="$2" base path label value i count
  H_ERR=()

  [[ "$name" =~ ^[A-Za-z0-9._-]+$ ]] || {
    h_err "layout '$name': invalid name"
    return 1
  }
  base=".layouts[\"$name\"]"
  label="layout $name"

  [[ "$(h_get "$base | tag" "$file")" == "!!map" ]] || {
    h_err "$label: not found or not a map"
    return 1
  }

  local has_placement has_workspace
  has_placement=false; has_workspace=false
  h_has "$base.placement" "$file" && has_placement=true
  h_has "$base.workspace" "$file" && has_workspace=true

  if $has_placement && $has_workspace; then
    h_err "$label: 'placement' and 'workspace' are mutually exclusive"
    return 1
  fi
  if ! $has_placement && ! $has_workspace; then
    h_err "$label: needs either 'placement' or 'workspace'"
    return 1
  fi

  h_validate_vars "$file" "$base" "$label"
  if h_has "$base.focus" "$file"; then
    [[ "$(h_get "$base.focus | tag" "$file")" == "!!bool" ]] || \
      h_err "$label: 'focus' must be true or false"
  fi

  if $has_placement; then
    h_check_keys "$file" "$base" "description placement target panes vars label focus" "$label"
    value=$(h_get "$base.placement" "$file")
    case "$value" in
      tab|workspace) ;;
      *) h_err "$label: 'placement' must be tab or workspace, got '$value'" ;;
    esac
    h_check_nonempty "$file" "$base" "$label" label
    if h_has "$base.target" "$file"; then
      h_validate_target "$file" "$base.target" "$label"
    elif ! h_targets_complete "$file" "$base"; then
      h_err "$label: needs a 'target' (or one on every pane)"
    fi
    h_validate_panes "$file" "$base.panes" "$label"
  else
    h_check_keys "$file" "$base" "description workspace vars focus" "$label"
    h_check_keys "$file" "$base.workspace" "name tabs" "$label workspace"
    value=$(h_get "$base.workspace.name" "$file")
    [[ -n "$value" && "$value" != "null" ]] || \
      h_err "$label workspace: needs a 'name'"
    count=$(h_get "$base.workspace.tabs | length" "$file")
    if [[ ! "$count" =~ ^[0-9]+$ ]] || (( count < 1 )); then
      h_err "$label workspace: 'tabs' must list at least one tab"
      return 1
    fi
    for ((i = 0; i < count; i++)); do
      local tab_label="$label tab $i"
      h_check_keys "$file" "$base.workspace.tabs[$i]" "target panes label when" "$tab_label"
      h_check_nonempty "$file" "$base.workspace.tabs[$i]" "$tab_label" label
      h_validate_when "$file" "$base" "$base.workspace.tabs[$i]" "$tab_label"
      if h_has "$base.workspace.tabs[$i].target" "$file"; then
        h_validate_target "$file" "$base.workspace.tabs[$i].target" "$tab_label"
      elif ! h_targets_complete "$file" "$base.workspace.tabs[$i]"; then
        h_err "$tab_label: needs a 'target' (or one on every pane)"
      fi
      h_validate_panes "$file" "$base.workspace.tabs[$i].panes" "$tab_label"
    done
  fi

  (( ${#H_ERR[@]} == 0 ))
}

# h_validate_config FILE returns 1 when any layout fails.
h_validate_config() {
  local file="$1" name ok=0
  while IFS= read -r name; do
    [[ -z "$name" ]] && continue
    h_validate_layout "$file" "$name" || ok=1
  done < <(h_layout_names "$file")
  return "$ok"
}


# ── execution layer. Thin side effects around the tested builders.

# h_exec runs H_ARGS through herdr and stores the result in H_JSON.
h_exec() {
  H_JSON=$(herdr "${H_ARGS[@]}")
}

# h_exec_agent_start KIND PANE LABEL prints the agent name it started.
# Fresh split panes reject agent start for about a second, so retry.
# On failure the pane stays a plain shell and the layout continues.
h_exec_agent_start() {
  local kind="$1" pane="$2" label="$3" name suffix i
  name=$(h_agent_name "$label" "$kind")
  suffix=1
  while h_agent_taken "$name" "$(herdr agent list)"; do
    suffix=$((suffix + 1))
    name="$(h_agent_name "$label" "$kind")-$suffix"
  done
  h_args_agent_start "$name" "$kind" "$pane"
  for i in 1 2 3 4 5 6 7 8 9 10; do
    if H_JSON=$(herdr "${H_ARGS[@]}" 2>/dev/null); then
      printf '%s' "$name"
      return 0
    fi
    sleep 0.5
  done
  echo "h: agent start failed; the pane stays a plain shell" >&2
  return 0
}

# h_exec_git_worktree REPO BRANCH BASE PATH [TRACK] creates a git
# worktree. Empty BASE attaches an existing branch, otherwise a new
# branch is made. TRACK true makes the new branch track BASE.
h_exec_git_worktree() {
  local repo="$1" branch="$2" base="$3" path="$4" track="${5:-false}"
  if [[ -n "$base" && "$track" == "true" ]]; then
    git -C "$repo" worktree add -q --track -b "$branch" "$path" "$base"
  elif [[ -n "$base" ]]; then
    git -C "$repo" worktree add -b "$branch" "$path" "$base"
  else
    git -C "$repo" worktree add "$path" "$branch"
  fi
}

# h_apply_exclude REPO keeps .worktree out of git status.
h_apply_exclude() {
  local repo="$1"
  git -C "$repo" check-ignore -q ".worktree" && return 0
  grep -qxF ".worktree/" "$repo/.git/info/exclude" 2>/dev/null && return 0
  printf '%s\n' ".worktree/" >> "$repo/.git/info/exclude"
}

# h_ask_base_ref CURRENT DEFAULT asks which ref to branch from.
# Enter keeps the current checkout, y takes the repo default.
h_ask_base_ref() {
  local current="$1" default="$2" reply=""
  printf 'h: branch from default (%s) instead of current (%s)? [y/N] ' \
    "$default" "$current" >&2
  read -r reply || true
  if [[ "$reply" =~ ^[Yy] ]]; then
    printf '%s' "$default"
  else
    printf '%s' "$current"
  fi
}

# ── orchestration.

# h_layout_needs_git FILE NAME: true when the layout uses a worktree
# target without 'repo:' or any $REPO or $BRANCH placeholder.
h_layout_needs_git() {
  local file="$1" base=".layouts[\"$2\"]" n s
  n=$(h_get "[$base | .. | select(tag == \"!!map\" and .kind == \"worktree\" and (has(\"repo\") | not))] | length" "$file")
  (( n > 0 )) && return 0
  s=$(h_get "$base | .. | select(type == \"!!str\")" "$file")
  [[ "$s" == *'$REPO'* || "$s" == *'$BRANCH'* ]]
}

# h_find_worktree REPO BRANCH prints the path of the worktree that has
# BRANCH checked out, at any path. Prints nothing when there is none.
h_find_worktree() {
  git -C "$1" worktree list --porcelain 2>/dev/null |
    awk -v b="refs/heads/$2" '/^worktree /{p=substr($0, 10)} $0 == "branch " b {print p; exit}'
}

# h_resolve_target FILE TPATH BRANCH_VALUE REPO resolves one target.
# Sets H_T_KIND, H_T_PATH, H_T_BRANCH, H_T_ACTION, H_T_BASE, plus
# H_T_REPO (the repo of a 'repo:' target, else empty) and H_T_TRACK
# (true when the new branch tracks origin/<branch>).
# BRANCH_VALUE is the filled slot value, empty for literal branches.
h_resolve_target() {
  local file="$1" tpath="$2" slot_value="$3" repo="$4"
  local kind branch explicit policy existing base
  H_T_REPO=""; H_T_TRACK=false
  kind=$(h_get "$tpath.kind" "$file")
  if [[ "$kind" == "folder" ]]; then
    local path_value
    path_value=$(h_get "$tpath.path" "$file")
    if [[ "$path_value" == "ask" || -n "$slot_value" ]]; then
      path_value="$slot_value"
    fi
    H_T_KIND=folder
    H_T_PATH=$(h_expand "$path_value" "$repo" "") || return 1
    H_T_BRANCH="" ; H_T_ACTION="" ; H_T_BASE=""
    return 0
  fi

  branch=$(h_get "$tpath.branch" "$file")
  if [[ "$branch" == "ask" || -n "$slot_value" ]]; then
    branch="$slot_value"
  else
    branch=$(h_expand "$branch" "$repo" "") || return 1
  fi
  if [[ -z "$branch" ]] && h_has "$tpath.default" "$file"; then
    branch=$(h_expand "$(h_get "$tpath.default" "$file")" "$repo" "") || return 1
  fi
  if [[ -z "$branch" ]]; then
    h_err "empty branch and no 'default' ($tpath)"
    return 1
  fi
  if h_has "$tpath.repo" "$file"; then
    h_resolve_repo_target "$file" "$tpath" "$branch" "$repo"
    return
  fi
  explicit=$(h_get "$tpath.path" "$file")
  [[ "$explicit" == "null" ]] && explicit=""
  existing=$(h_get "$tpath.existing" "$file")
  [[ "$existing" == "null" || -z "$existing" ]] && existing=open

  H_T_KIND=worktree
  H_T_BRANCH="$branch"
  H_T_PATH=$(h_worktree_path "$branch" "$repo" "$explicit") || return 1
  H_T_ACTION=$(h_worktree_action "$branch" "$H_T_PATH" "$existing" "$repo") \
    || return 1
  H_T_BASE=""
  if [[ "$H_T_ACTION" == "create-new" ]]; then
    policy=$(h_get "$tpath.base_ref" "$file")
    if [[ "$policy" == "null" || -z "$policy" ]]; then policy=ask; fi
    base=$(h_base_ref "$policy" "$H_CURRENT_BRANCH" "$H_DEFAULT_BRANCH")
    if [[ "$base" == "ask" ]]; then
      base=$(h_ask_base_ref "$H_CURRENT_BRANCH" "$H_DEFAULT_BRANCH")
    fi
    H_T_BASE="$base"
  fi
  return 0
}

# h_resolve_repo_target FILE TPATH BRANCH REPO resolves a target with
# 'repo:' entirely with git. A worktree that has BRANCH checked out wins.
# Otherwise 'path' is required (no path: lookup only, so an error), and
# 'existing' and create apply. 'base_ref: remote' fetches origin/BRANCH
# when there is no local branch. Sets the same H_T_* as h_resolve_target.
h_resolve_repo_target() {
  local file="$1" tpath="$2" branch="$3" repo="$4"
  local grepo found explicit existing policy base current def
  grepo=$(h_expand "$(h_get "$tpath.repo" "$file")" "$repo" "$branch") || return 1
  if ! git -C "$grepo" rev-parse --git-dir >/dev/null 2>&1; then
    h_err "repo not found: $grepo"
    return 1
  fi
  H_T_KIND=worktree; H_T_REPO="$grepo"; H_T_BRANCH="$branch"; H_T_BASE=""
  found=$(h_find_worktree "$grepo" "$branch")
  if [[ -n "$found" ]]; then
    H_T_PATH="$found"; H_T_ACTION=open
    return 0
  fi
  explicit=$(h_get "$tpath.path" "$file")
  if [[ "$explicit" == "null" || -z "$explicit" ]]; then
    h_err "$grepo: no worktree has branch '$branch' checked out"
    return 1
  fi
  H_T_PATH=$(h_expand "$explicit" "$repo" "$branch") || return 1
  existing=$(h_get "$tpath.existing" "$file")
  [[ "$existing" == "null" || -z "$existing" ]] && existing=open
  H_T_ACTION=$(h_worktree_action "$branch" "$H_T_PATH" "$existing" "$grepo") \
    || return 1
  [[ "$H_T_ACTION" == "create-new" ]] || return 0
  policy=$(h_get "$tpath.base_ref" "$file")
  if [[ "$policy" == "null" || -z "$policy" ]]; then policy=ask; fi
  if [[ "$policy" == "remote" ]]; then
    if ! git -C "$grepo" fetch -q origin \
      "+refs/heads/$branch:refs/remotes/origin/$branch" 2>/dev/null; then
      h_err "$grepo: branch '$branch' not found locally or on origin"
      return 1
    fi
    H_T_BASE="origin/$branch"; H_T_TRACK=true
    return 0
  fi
  current=$(git -C "$grepo" branch --show-current 2>/dev/null || true)
  def=$(cd "$grepo" && h_default_branch)
  base=$(h_base_ref "$policy" "$current" "$def")
  if [[ "$base" == "ask" ]]; then
    base=$(h_ask_base_ref "$current" "$def")
  fi
  H_T_BASE="$base"
  return 0
}

# h_run_panes T ROOT_PANE LABEL runs the pane chain of planned tab T.
# Prints nothing. Assumes the plan is complete.
h_run_panes() {
  local t="$1" root_pane="$2" label="$3" file="$H_FILE"
  local ppath="${P_TPATH[$t]}.panes" count i pane anchor ratio
  count="${P_PCOUNT[$t]}"
  (( count > 0 )) || return 0
  h_pane_extras "$t" 0 "$root_pane" "$label" || return 1
  local prev="$root_pane"
  for ((i = 1; i < count; i++)); do
    anchor="$prev"
    if [[ "$(h_get "$ppath[$i].from" "$file")" == "root" ]]; then anchor="$root_pane"; fi
    ratio=""
    if h_has "$ppath[$i].size" "$file"; then
      ratio=$(h_ratio "$(h_get "$ppath[$i].size" "$file")")
    fi
    h_args_pane_split "$anchor" "$(h_get "$ppath[$i].split" "$file")" "${P_PCWD[$t,$i]}" "$ratio"
    h_exec || return 1
    pane=$(h_json_pane "$H_JSON")
    [[ -n "$pane" ]] || { echo "h: could not parse pane split result" >&2; return 1; }
    h_pane_extras "$t" "$i" "$pane" "$label" || return 1
    prev="$pane"
  done
  return 0
}

# h_pane_extras T J PANE LABEL starts the agent or runs the command of
# pane J of planned tab T, then renames the pane.
h_pane_extras() {
  local t="$1" j="$2" pane="$3" label="$4" agent
  agent=$(h_get "${P_TPATH[$t]}.panes[$j].agent" "$H_FILE")
  if [[ -n "$agent" && "$agent" != "null" ]]; then
    h_exec_agent_start "$agent" "$pane" "$label" >/dev/null
  fi
  if [[ -n "${P_PRUN[$t,$j]:-}" ]]; then
    herdr pane run "$pane" "${P_PRUN[$t,$j]}" >/dev/null || return 1
  fi
  if [[ -n "${P_PNAME[$t,$j]:-}" ]]; then
    herdr pane rename "$pane" "${P_PNAME[$t,$j]}" >/dev/null || return 1
  fi
  return 0
}

# h_prepare_worktree gets a worktree ready for a plain tab create.
# Covers create and create-new actions; open needs no preparation.
h_prepare_worktree() {
  local repo="$1" branch="$2" path="$3" action="$4" base="$5"
  if [[ "$action" == "create" ]]; then
    h_exec_git_worktree "$repo" "$branch" "" "$path" || return 1
  elif [[ "$action" == "create-new" ]]; then
    h_exec_git_worktree "$repo" "$branch" "$base" "$path" || return 1
  fi
  if [[ "$action" != "open" ]]; then
    herdr worktree list --cwd "$repo" --trust-repository >/dev/null 2>&1 || true
  fi
  if h_needs_exclude "$path" "$repo"; then
    h_apply_exclude "$repo"
  fi
  return 0
}

# h_slot_value FIELD LABEL prints the filled value for one slot.
# H_SLOTS holds "field|label|value" lines in declaration order.
h_slot_value() {
  local field="$1" label="$2" line f l
  local f l v
  while IFS='|' read -r f l v; do
    [[ -z "$f" ]] && continue
    if [[ "$f" == "$field" && "$l" == "$label" ]]; then
      printf '%s' "$v"
      return 0
    fi
  done < <(printf '%s\n' ${H_SLOTS[@]+"${H_SLOTS[@]}"})
  return 0
}


# h_fill_slots FILE NAME VALUES... fills H_SLOTS ("field|label|value"
# lines) and H_VARS. Missing values are asked for. Empty values take the
# slot default; without one they are an error. Var 'forbid' rules apply.
h_fill_slots() {
  local file="$1" name="$2"; shift 2
  local values=("$@") base
  local fields=() labels=() markers=() f l m i value forbid
  base=".layouts[\"$name\"]"
  H_SLOTS=(); H_VARS=()
  while IFS='|' read -r f l m; do
    [[ -z "$f" ]] && continue
    fields+=("$f"); labels+=("$l"); markers+=("$m")
  done < <(h_collect_slots "$file" "$name")
  while (( ${#values[@]} < ${#fields[@]} )); do
    i=${#values[@]}
    value=$(h_ask_slot "${fields[$i]}" "${labels[$i]}" "${markers[$i]}") || return 1
    values+=("$value")
  done
  for ((i = 0; i < ${#fields[@]}; i++)); do
    value=$(h_fill_slot "${values[$i]}" "${markers[$i]}") || {
      echo "h: no value given for '${fields[$i]}' (${labels[$i]})" >&2
      return 1
    }
    if [[ "${fields[$i]}" == "var" ]]; then
      forbid=$(h_get "$base.vars[\"${labels[$i]}\"].forbid // \"\"" "$file")
      if [[ -n "$forbid" ]] && h_forbidden "$value" "$forbid"; then
        echo "h: '${labels[$i]}' must not contain any of '$forbid', got '$value'" >&2
        return 1
      fi
      H_VARS[${labels[$i]^^}]="$value"
    fi
    H_SLOTS+=("${fields[$i]}|${labels[$i]}|$value")
  done
  return 0
}

# A resolved target is stored as one record string: the H_T_* fields
# joined by \x1f. h_rec_save prints it, h_rec_load restores H_T_*.
h_rec_save() {
  printf '%s\x1f' "$H_T_KIND" "$H_T_PATH" "$H_T_BRANCH" "$H_T_ACTION" \
    "$H_T_BASE" "$H_T_REPO" "$H_T_TRACK"
}
h_rec_load() {
  IFS=$'\x1f' read -r H_T_KIND H_T_PATH H_T_BRANCH H_T_ACTION H_T_BASE \
    H_T_REPO H_T_TRACK <<<"$1"
}

# h_plan_target TPATH SLOT_LABEL resolves one target into H_REC and
# registers the worktree it may create. Errors on a missing folder and
# on two different targets creating the same path.
h_plan_target() {
  local tpath="$1" sl="$2" kind slot
  kind=$(h_get "$tpath.kind" "$H_FILE")
  if [[ "$kind" == "worktree" ]]; then
    slot=$(h_slot_value branch "$sl")
  else
    slot=$(h_slot_value path "$sl")
  fi
  h_resolve_target "$H_FILE" "$tpath" "$slot" "$H_REPO" || return 1
  if [[ "$H_T_KIND" == "folder" && ! -d "$H_T_PATH" ]]; then
    echo "h: folder not found: $H_T_PATH" >&2
    return 1
  fi
  H_REC=$(h_rec_save)
  if [[ "$H_T_ACTION" == create* ]]; then
    local key="$H_T_REPO|$H_T_BRANCH"
    if [[ -n "${P_CREATES[$H_T_PATH]+x}" && "${P_CREATES[$H_T_PATH]}" != "$key" ]]; then
      echo "h: two targets create the same path: $H_T_PATH" >&2
      return 1
    fi
    P_CREATES[$H_T_PATH]="$key"
  fi
  return 0
}

# h_plan_tab T TPATH SLOT_LABEL MODE plans tab T: targets, label, cwds,
# pane names and commands. MODE is tab, workspace (placement) or ws-tab
# (a tab of a workspace layout). Nothing is created.
h_plan_tab() {
  local t="$1" tpath="$2" sl="$3" mode="$4" file="$H_FILE"
  local tabrec="" rootrec count j v root_cwd="" split_cwd rec branch
  local -a panerecs=()
  if h_has "$tpath.target" "$file"; then
    h_plan_target "$tpath.target" "$sl" || return 1
    tabrec="$H_REC"
  fi
  count=$(h_get "$tpath.panes | length" "$file")
  [[ "$count" =~ ^[0-9]+$ ]] || count=0
  for ((j = 0; j < count; j++)); do
    panerecs[j]=""
    if h_has "$tpath.panes[$j].target" "$file"; then
      h_plan_target "$tpath.panes[$j].target" "$sl pane $j" || return 1
      panerecs[j]="$H_REC"
    fi
  done
  rootrec="${panerecs[0]:-$tabrec}"
  P_TPATH[$t]="$tpath"; P_PCOUNT[$t]="$count"; P_ROOT[$t]="$rootrec"

  # label: explicit, else from the tab target (else the root pane target)
  P_XLABEL[$t]=false
  if h_has "$tpath.label" "$file"; then
    v=$(h_get "$tpath.label" "$file")
    if [[ "$v" == "ask" ]]; then
      v=$(h_slot_value label "$sl")
    else
      v=$(h_expand "$v" "$H_REPO" "") || return 1
    fi
    P_LABEL[$t]="$v"; P_XLABEL[$t]=true
  else
    h_rec_load "${tabrec:-$rootrec}"
    if [[ "$H_T_KIND" == "worktree" ]]; then
      P_LABEL[$t]="$H_T_BRANCH"
    else
      P_LABEL[$t]=$(basename "$H_T_PATH")
    fi
  fi

  # cwds. The root cwd override only applies to tab layouts.
  h_rec_load "$rootrec"
  if [[ "$mode" != "ws-tab" ]] && h_has "$tpath.panes[0].cwd" "$file"; then
    root_cwd=$(h_expand "$(h_get "$tpath.panes[0].cwd" "$file")" "$H_REPO" "$H_T_BRANCH") \
      || return 1
  fi
  if [[ "$mode" == "workspace" && "$H_T_KIND" == "worktree" && -z "$H_T_REPO" \
    && -n "$root_cwd" && "$root_cwd" != "$H_T_PATH" ]]; then
    echo "h: root cwd override is not supported for worktree workspaces" >&2
    return 1
  fi
  P_CWD[$t]="${root_cwd:-$H_T_PATH}"
  # herdr creates the workspace through its worktree commands only for
  # the first tab of a workspace with a worktree target without 'repo:'.
  P_HERDR[$t]=false
  if [[ "$t" == 0 && "$mode" != "tab" && "$H_T_KIND" == "worktree" && -z "$H_T_REPO" ]]; then
    P_HERDR[$t]=true
  fi
  split_cwd=""
  if [[ -n "$tabrec" ]]; then h_rec_load "$tabrec"; split_cwd="$H_T_PATH"; fi
  [[ "$mode" == "ws-tab" ]] || split_cwd="${root_cwd:-$split_cwd}"

  for ((j = 0; j < count; j++)); do
    rec="${panerecs[j]:-$tabrec}"
    h_rec_load "$rec"; branch="$H_T_BRANCH"
    if (( j > 0 )); then
      if h_has "$tpath.panes[$j].cwd" "$file"; then
        P_PCWD[$t,$j]=$(h_expand "$(h_get "$tpath.panes[$j].cwd" "$file")" "$H_REPO" "$branch") \
          || return 1
      elif [[ -n "${panerecs[j]}" ]]; then
        P_PCWD[$t,$j]="$H_T_PATH"
      else
        P_PCWD[$t,$j]="$split_cwd"
      fi
    fi
    P_PRUN[$t,$j]=""; P_PNAME[$t,$j]=""
    if h_has "$tpath.panes[$j].run" "$file"; then
      P_PRUN[$t,$j]=$(h_expand "$(h_get "$tpath.panes[$j].run" "$file")" "$H_REPO" "$branch") \
        || return 1
    fi
    if h_has "$tpath.panes[$j].name" "$file"; then
      P_PNAME[$t,$j]=$(h_expand "$(h_get "$tpath.panes[$j].name" "$file")" "$H_REPO" "$branch") \
        || return 1
    fi
  done

  # worktrees git prepares before any herdr call, once per path
  for rec in "$tabrec" ${panerecs[@]+"${panerecs[@]}"}; do
    [[ -n "$rec" ]] || continue
    [[ "$rec" == "$rootrec" && "${P_HERDR[$t]}" == true ]] && continue
    h_rec_load "$rec"
    [[ "$H_T_KIND" == "worktree" ]] || continue
    [[ -n "$H_T_REPO" && "$H_T_ACTION" == "open" ]] && continue
    [[ -z "${P_GIT_SEEN[$H_T_PATH]+x}" ]] || continue
    P_GIT_SEEN[$H_T_PATH]=1
    P_GIT+=("$rec")
  done
  return 0
}

# h_plan_reset clears the plan of the previous run.
h_plan_reset() {
  P_N=0; P_GIT=()
  unset P_TPATH P_PCOUNT P_ROOT P_LABEL P_XLABEL P_CWD P_HERDR P_PCWD P_PRUN P_PNAME P_CREATES P_GIT_SEEN
  declare -ga P_TPATH=() P_PCOUNT=() P_ROOT=() P_LABEL=() P_XLABEL=() P_CWD=() P_HERDR=()
  declare -gA P_PCWD=() P_PRUN=() P_PNAME=() P_CREATES=() P_GIT_SEEN=()
}

# h_plan_layout FILE NAME plans every tab of a layout whose slots are
# filled. Sets P_* and P_WSNAME. Tabs whose 'when' var is empty are
# skipped. Runs every check, but creates nothing.
h_plan_layout() {
  local file="$1" name="$2" base=".layouts[\"$2\"]" i count tpath v mode
  H_FILE="$file"
  h_plan_reset
  P_WSNAME=""
  if h_has "$base.workspace" "$file"; then
    P_MODE=ws
    v=$(h_get "$base.workspace.name" "$file")
    [[ "$v" == "ask" ]] && v=$(h_slot_value name "layout $name")
    P_WSNAME=$(h_expand "$v" "$H_REPO" "") || return 1
    count=$(h_get "$base.workspace.tabs | length" "$file")
    for ((i = 0; i < count; i++)); do
      tpath="$base.workspace.tabs[$i]"
      if h_has "$tpath.when" "$file"; then
        v=$(h_expand "$(h_get "$tpath.when" "$file")" "$H_REPO" "") || return 1
        [[ -n "$v" ]] || continue
      fi
      h_plan_tab "$P_N" "$tpath" "layout $name tab $i" ws-tab || return 1
      P_N=$((P_N + 1))
    done
    (( P_N > 0 )) || { echo "h: layout '$name': every tab was skipped" >&2; return 1; }
  else
    P_MODE=$(h_get "$base.placement" "$file")
    mode=tab; [[ "$P_MODE" == "workspace" ]] && mode=workspace
    h_plan_tab 0 "$base" "layout $name" "$mode" || return 1
    P_N=1
  fi
  return 0
}

# h_check_labels refuses a workspace or tab label that already exists.
h_check_labels() {
  local json ws_args=()
  case "$P_MODE" in
    ws|workspace)
      local label="$P_WSNAME"
      [[ "$P_MODE" == "workspace" ]] && label="${P_LABEL[0]}"
      json=$(herdr workspace list) || return 1
      if h_label_taken "$label" "$json" workspaces; then
        echo "h: workspace '$label' already exists; stopping" >&2
        return 1
      fi
      ;;
    tab)
      [[ -n "${HERDR_WORKSPACE_ID:-}" ]] && ws_args=(--workspace "$HERDR_WORKSPACE_ID")
      json=$(herdr tab list ${ws_args[@]+"${ws_args[@]}"}) || return 1
      if h_label_taken "${P_LABEL[0]}" "$json" tabs; then
        echo "h: tab '${P_LABEL[0]}' already exists in this workspace; stopping" >&2
        return 1
      fi
      ;;
  esac
  return 0
}

# h_run_layout FILE NAME VALUES... executes one validated layout.
# Every value is filled and every target resolved and checked before
# the first git or herdr write.
h_run_layout() {
  local file="$1" name="$2"; shift 2
  local values=("$@")
  local base=".layouts[\"$name\"]"
  local t rec ws_id="" root_pane tab_id label

  h_validate_layout "$file" "$name" || return 1

  H_REPO=""; H_CURRENT_BRANCH=""; H_DEFAULT_BRANCH=""
  if h_layout_needs_git "$file" "$name"; then
    H_REPO=$(h_main_checkout) || {
      echo "h: layout '$name' needs a git checkout, but this is not one" >&2
      return 1
    }
    H_CURRENT_BRANCH=$(git branch --show-current 2>/dev/null || true)
    H_DEFAULT_BRANCH=$(cd "$H_REPO" && h_default_branch)
  fi
  H_FOCUS=--focus
  [[ "$(h_get "$base.focus" "$file")" == "false" ]] && H_FOCUS=--no-focus

  h_fill_slots "$file" "$name" ${values[@]+"${values[@]}"} || return 1
  h_plan_layout "$file" "$name" || return 1
  h_check_labels || return 1

  # All checks passed; create.
  for rec in ${P_GIT[@]+"${P_GIT[@]}"}; do
    h_rec_load "$rec"
    if [[ -n "$H_T_REPO" ]]; then
      if [[ "$H_T_ACTION" == "create" ]]; then
        h_exec_git_worktree "$H_T_REPO" "$H_T_BRANCH" "" "$H_T_PATH" || return 1
      else
        h_exec_git_worktree "$H_T_REPO" "$H_T_BRANCH" "$H_T_BASE" "$H_T_PATH" "$H_T_TRACK" || return 1
      fi
    else
      h_prepare_worktree "$H_REPO" "$H_T_BRANCH" "$H_T_PATH" "$H_T_ACTION" "$H_T_BASE" || return 1
    fi
  done

  for ((t = 0; t < P_N; t++)); do
    h_rec_load "${P_ROOT[$t]}"
    label="${P_LABEL[$t]}"
    if (( t == 0 )) && [[ "$P_MODE" != "tab" ]]; then
      if [[ "${P_HERDR[$t]}" == true ]]; then
        case "$H_T_ACTION" in
          open) h_args_worktree_open "$H_REPO" "$H_T_PATH" "$label" ;;
          create) h_args_worktree_create "$H_REPO" "$H_T_BRANCH" "" "$H_T_PATH" "$label" ;;
          create-new) h_args_worktree_create "$H_REPO" "$H_T_BRANCH" "$H_T_BASE" "$H_T_PATH" "$label" ;;
        esac
      elif [[ "$P_MODE" == "ws" ]]; then
        h_args_workspace_create "${P_CWD[$t]}" "$P_WSNAME"
      else
        h_args_workspace_create "${P_CWD[$t]}" "$label"
      fi
      h_exec || return 1
      ws_id=$(h_json_workspace_id "$H_JSON")
      tab_id=$(h_json_tab_id "$H_JSON")
      if [[ "$P_MODE" == "ws" && "${P_XLABEL[$t]}" == true && "${P_HERDR[$t]}" != true ]]; then
        herdr tab rename "$tab_id" "$label" >/dev/null || return 1
      fi
    else
      h_args_tab_create "$ws_id" "${P_CWD[$t]}" "$label"
      h_exec || return 1
    fi
    root_pane=$(h_json_root_pane "$H_JSON")
    if [[ -z "$root_pane" ]]; then
      echo "h: could not parse the create result" >&2; return 1
    fi
    h_run_panes "$t" "$root_pane" "$label" || return 1
  done
  if [[ "$P_MODE" == "ws" ]]; then
    echo "h: workspace ready: $P_WSNAME ($ws_id)" >&2
  else
    echo "h: session ready: ${P_LABEL[0]}" >&2
  fi
  return 0
}

# ──────────────────────────────────────────────────────────────────────
# Main. Runs only when executed, never when sourced by the test.
# ──────────────────────────────────────────────────────────────────────

h_usage() {
  cat <<'EOF'
h — config-driven herdr session runner

Usage:
  h                    pick a layout interactively
  h <layout> [values]  run a layout; values fill open slots in order
  h -h | --help        this help

Layouts live in ~/.config/herdr/layouts.yaml.
Preconditions: a herdr pane (HERDR_ENV=1) and the herdr binary.
EOF
}

h_missing_config() {
  cat >&2 <<'EOF'
h: no layouts found. Create ~/.config/herdr/layouts.yaml, for example:

layouts:
  pi-quick:
    description: Single pi agent pane
    placement: tab
    target: { kind: folder, path: ask }
    panes:
      - agent: pi

Every field is documented in https://github.com/PhilippOesch/herdr-layouts#readme
EOF
}

h_main() {
  case "${1:-}" in
    -h|--help) h_usage; return 0 ;;
  esac

  [[ "${HERDR_ENV:-}" == "1" ]] || {
    echo "h: not inside a herdr pane (HERDR_ENV != 1)" >&2
    return 1
  }
  command -v herdr >/dev/null 2>&1 || {
    echo "h: herdr binary not found in PATH" >&2
    return 1
  }

  h_config_usable "$H_CONFIG" || { h_missing_config; return 1; }
  h_validate_config "$H_CONFIG" || {
    echo "h: fix the layouts listed above, then retry." >&2
    return 1
  }

  if [[ -n "${1:-}" ]]; then
    local name="$1"; shift
    h_run_layout "$H_CONFIG" "$name" "$@" || return 1
  else
    local picked
    picked=$(h_pick_layout "$H_CONFIG") || return 0
    h_run_layout "$H_CONFIG" "$picked" || return 1
  fi
  return 0
}

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
  h_main "$@"
fi
