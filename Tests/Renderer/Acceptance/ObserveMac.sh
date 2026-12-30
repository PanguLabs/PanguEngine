#!/bin/sh
set -eu

if [ "$1" = "--origin" ]; then
    sampler=$2
    app=$3
    points=$4
    window=
    while read -r request && [ "$request" = sample ]; do
        sample=$("$sampler" "$app" "$points")
        current=${sample%% *}
        [ -z "$window" ] || [ "$window" = "$current" ] || exit 1
        window=$current
        printf '%s %s\n' "$app" "${sample#* }"
    done
    exit 0
fi

executable=$1
sampler=$2
shift 2
DYLD_PRINT_LIBRARIES=1 "$executable" "$@" > first-frame.stdout 2> first-frame.stderr &
app=$!
trap 'kill "$app" 2>/dev/null || :; wait "$app" 2>/dev/null || :' EXIT
deadline=$(($(date +%s) + 45))
sampledA=false
sampledB=false
sample=none
captureDenied=false
projectColor=${PANGU_EXPECT_PROJECT_COLOR:-}
sample_window() {
    if sample=$("$sampler" "$app" 2> sampler.stderr); then
        return
    fi
    cat sampler.stderr >&2
    if [ "${PANGU_OBSERVE_PROJECT_GAME:-}" = 1 ] && grep -q 'requires Screen Recording permission' sampler.stderr; then
        captureDenied=true
        touch stop
    else
        return 1
    fi
}

while kill -0 "$app" 2>/dev/null; do
    if [ "$(date +%s)" -ge "$deadline" ]; then
        cat first-frame.stdout first-frame.stderr
        echo "AppKit first frame timed out (A=$sampledA B=$sampledB last=$sample)" >&2
        exit 1
    fi
    if [ "$captureDenied" = true ]; then
        sleep 0.05
        continue
    fi
    if [ -n "$projectColor" ]; then
        if [ "$sampledA" = false ] && grep -Eq '^first-triangle present-request-progress=[1-9][0-9]*$' first-frame.stdout; then
            sample_window
            if [ "$sample" = "$projectColor" ]; then
                sampledA=true
                echo "Metal window colors: project pixel $sample (sRGB RGB8)"
                touch stop
            fi
        fi
        sleep 0.05
        continue
    fi
    if [ "$sampledA" = false ] && grep -Eq '^first-frame present-request-progress=([6-9][0-9]|[1-9][0-9][0-9]+)$' first-frame.stdout; then
        sample_window
        if [ "$sample" = '#3F99C8' ]; then
            sampledA=true
            echo "A: window center $sample (sRGB RGB8)"
            touch second-color
        fi
    elif [ "$sampledA" = true ] && [ "$sampledB" = false ] && grep -Eq '^first-frame present-request-progress=(1[2-9][0-9]|[2-9][0-9][0-9]|[1-9][0-9][0-9][0-9]+)$' first-frame.stdout; then
        sample_window
        if [ "$sample" = '#FF0000' ]; then
            sampledB=true
            echo "B: window center $sample (sRGB RGB8)"
            touch stop
        fi
    fi
    sleep 0.05
done

result=0
wait "$app" || result=$?
trap - EXIT
cat first-frame.stdout first-frame.stderr
if [ "$result" -eq 1 ] &&
    grep -q 'Failed to enumerate any physical Metal devices' first-frame.stdout &&
    grep -Eq '^Pangu Application: (error domain=70672e72656e64 code=261|No renderer device available)$' first-frame.stderr &&
    ! grep -q '^first-frame ' first-frame.stdout; then
    echo "Metal unavailable; Open failure and exit verified"
    exit 0
fi

if [ -n "$projectColor" ]; then
    if [ "$result" -ne 0 ] ||
        ! grep -Eq '^first-triangle present-requests=[1-9][0-9]* skipped=[0-9]+ failures=0$' first-frame.stdout; then
        echo "Project exited $result or submitted no frames" >&2
        exit 1
    fi
    if [ "$captureDenied" = true ]; then
        echo "Screen Recording unavailable; project present calls and normal exit verified"
    elif [ "$sampledA" != true ]; then
        echo "AppKit stopped before the project pixel was sampled: $sample" >&2
        exit 1
    fi
    exit 0
fi

if [ "$captureDenied" = true ] && [ "$result" -eq 0 ] &&
    grep -Eq '^first-frame present-requests=(1[2-9][0-9]|[2-9][0-9][0-9]|[1-9][0-9][0-9][0-9]+) skipped=[0-9]+ failures=0$' first-frame.stdout; then
    echo "Screen Recording unavailable; present calls and normal exit verified without pixel sampling"
    exit 0
fi
if [ "$sampledA" != true ] || [ "$sampledB" != true ]; then
    echo "AppKit stopped before both colors were sampled (A=$sampledA B=$sampledB last=$sample)" >&2
    exit 1
fi
[ "$result" -eq 0 ] &&
    grep -Eq '^first-frame present-requests=(1[2-9][0-9]|[2-9][0-9][0-9]|[1-9][0-9][0-9][0-9]+) skipped=[0-9]+ failures=0$' first-frame.stdout &&
    echo "Metal window colors, present calls and normal exit verified"
