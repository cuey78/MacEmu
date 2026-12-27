#!/bin/sh
# Split gencpu output cpuemu.cpp into cpuemu1..8.cpp on #ifdef PART_n markers.
# Each part gets the shared prologue (everything before the first marker).
# Tracks #if/#ifdef/#ifndef vs #endif nesting so nested #endifs don't end the part.
set -e
dir="$1"
src="$dir/cpuemu.cpp"

# Extract prologue (everything before first "#ifdef PART_1")
awk '/^#ifdef PART_1/{exit} {print}' "$src" > "$dir/cpuemu_prologue.cpp"

for n in 1 2 3 4 5 6 7 8; do
    : > "$dir/cpuemu$n.body"
done

part=""
depth=0
while IFS= read -r line; do
    case "$line" in
        "#ifdef PART_"*)
            part="${line#\#ifdef PART_}"
            depth=1
            continue
            ;;
    esac
    if [ -n "$part" ]; then
        case "$line" in
            "#if "*|"#ifdef "*|"#ifndef "*) depth=$((depth+1)) ;;
            "#endif")
                depth=$((depth-1))
                if [ "$depth" -eq 0 ]; then part=""; continue; fi
                ;;
        esac
        printf '%s\n' "$line" >> "$dir/cpuemu$part.body"
    fi
done < "$src"

for n in 1 2 3 4 5 6 7 8; do
    cat "$dir/cpuemu_prologue.cpp" "$dir/cpuemu$n.body" > "$dir/cpuemu$n.cpp"
    rm -f "$dir/cpuemu$n.body"
done
rm -f "$dir/cpuemu_prologue.cpp"
