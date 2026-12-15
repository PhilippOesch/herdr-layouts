# herdr-layouts

`h`: a bash runner that opens herdr tabs and workspaces from layouts in
`~/.config/herdr/layouts.yaml`.

## Files

- `h`: the runner. One self-contained file. Pure helpers come first and are sourced by the tests.
- `test.sh`, `fixtures/`: schema and planning tests. Run `bash test.sh` after every change.
- `README.md`: documents every layout field. A new or changed field updates the README in the same change.
- `layouts.example.yaml`: generic starter layouts, copied by the installer.
- `install.sh`: install and update.

## Rules

- `install.sh` stays safe to rerun and warn-only: it never installs dependencies, never edits shell rc files, never overwrites `layouts.yaml`.
- Public repo: no employer, customer or internal repo names in code, tests, fixtures or docs. Use neutral names (`app`, `~/code`).
