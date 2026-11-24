#!/bin/bash
# Renames the dashboard/ folder to frontend/, in the Echo repo. Run it from the repo root, with everything committed:
#
#     ./rename-dashboard-to-frontend.sh
#
# What it changes:
#   - git mv dashboard frontend
#   - add_subdirectory(dashboard) in the root CMakeLists.txt
#   - the word "dashboard" on line 2 of frontend/CMakeLists.txt (its comment)
#   - deletes build/ (CMake puts the assets in build/<folder name>/, and the old build tree still points at dashboard/)
# What it doesn't touch: any C++ file. The #includes are relative to frontend/src, and Dashboard is still the name of the home screen class.
# At the end it lists every other mention of "dashboard" in the files that usually hold a path (.vscode, .gitignore, README.md, ...) for you to check.

set -euo pipefail

fail() { echo "rename: $1" >&2; exit 1; }

git rev-parse --is-inside-work-tree >/dev/null 2>&1 || fail "this isn't a git repository"
cd "$(git rev-parse --show-toplevel)"

[ -d dashboard ] || fail "there is no dashboard/ folder here (already renamed?)"
[ -f CMakeLists.txt ] || fail "no CMakeLists.txt in $(pwd): is this the repo root?"
[ ! -e frontend ] || fail "frontend/ already exists"
[ -z "$(git status --porcelain)" ] || fail "there are uncommitted changes. Commit them first, so the rename is a commit of its own."

git mv dashboard frontend
echo "moved dashboard/ -> frontend/"

# The root CMakeLists.txt. -i.bak works the same with GNU sed and with the sed that comes with macOS.
sed -E -i.bak 's/(add_subdirectory\([[:space:]]*)dashboard([[:space:])])/\1frontend\2/' CMakeLists.txt
rm -f CMakeLists.txt.bak
if grep -Eq 'add_subdirectory\([[:space:]]*frontend[[:space:])]' CMakeLists.txt; then
	echo "CMakeLists.txt: add_subdirectory(frontend)"
else
	echo "WARNING: no add_subdirectory(dashboard) was found in CMakeLists.txt. Point it at frontend by hand." >&2
fi

# The comment on line 2 of the frontend's CMakeLists.txt
if [ -f frontend/CMakeLists.txt ]; then
	perl -pi -e 's/\bdashboard\b/frontend/ if $. == 2' frontend/CMakeLists.txt
	echo "frontend/CMakeLists.txt line 2 now reads:"
	echo "    $(sed -n 2p frontend/CMakeLists.txt)"
	echo "    (check that it still makes sense)"
fi

if [ -d build ]; then
	rm -rf build
	echo "removed build/ (configure again: the assets will be in build/frontend/)"
fi

echo
echo "Other mentions of \"dashboard\" that may be a path or a name to update:"
found=0
for target in CMakeLists.txt frontend/CMakeLists.txt .vscode .gitignore README.md .github; do
	[ -e "$target" ] || continue
	if grep -rniIH --color=never 'dashboard' "$target" 2>/dev/null | sed "s|^|    |"; then found=1; fi
done
[ "$found" = 1 ] || echo "    none"

echo
echo "Next: configure and build again, then commit the rename."
