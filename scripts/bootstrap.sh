#!/bin/sh
# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

set -eu

cd "$(dirname "$0")/.."
deps="${SA_DEPS_DIR:-.deps}"
mkdir -p "$deps"

pin() {
    awk -v dependency="$1" '$1 == dependency { print $3 }' scripts/dependencies.lock
}

checkout() {
    directory="$deps/$1"
    url=$(awk -v dependency="$1" '$1 == dependency { print $2 }' scripts/dependencies.lock)
    revision=$(pin "$1")
    test -n "$url" && test -n "$revision"
    if [ ! -e "$directory/.git" ]; then
        git init -q "$directory"
        git -C "$directory" remote add origin "$url"
    fi
    if ! git -C "$directory" cat-file -e "$revision^{commit}" 2>/dev/null; then
        git -C "$directory" fetch --no-tags --depth 1 origin "$revision"
    fi
    git -C "$directory" checkout --detach "$revision"
    test "$(git -C "$directory" rev-parse HEAD)" = "$revision"
}

checkout recompiler
case "${1:-}" in
    --native-headers)
        exit 0
        ;;
    --release)
        ;;
    "")
        checkout game
        git -C "$deps/game" submodule update --init --depth 1 Zelda64RecompSyms lib/mm-decomp
        for input in lib/mm-decomp Zelda64RecompSyms; do
            test "$(git -C "$deps/game/$input" rev-parse HEAD)" = "$(pin "game/$input")"
        done
        for input in lib/N64ModernRuntime lib/rt64; do
            test "$(git -C "$deps/game" rev-parse "HEAD:$input")" = "$(pin "game/$input")"
        done
        checkout template
        ;;
    *)
        echo "Usage: $0 [--release|--native-headers]" >&2
        exit 2
        ;;
esac

git -C "$deps/recompiler" submodule update --init --recursive --depth 1
if git -C "$deps/recompiler" submodule status --recursive | grep -Eq '^[-+U]'; then
    echo "The recompiler submodule tree does not match the pinned revisions." >&2
    exit 1
fi

cmake -S "$deps/recompiler" -B "$deps/tool-build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$deps/tool-build" --target RecompModTool --parallel "${SA_BUILD_JOBS:-4}"
