# Git 预检协议与 PowerShell 端保持一致。函数可由 build.sh 加载。
_affected_git() {
    GIT_NO_LAZY_FETCH=1 GIT_OPTIONAL_LOCKS=0 GIT_TERMINAL_PROMPT=0 \
        git -c core.fsmonitor=false "$@"
}

_affected_fail() {
    printf 'Affected Git: %s\n' "$1" >&2
    return 2
}

_affected_hex() {
    local value=$1 result= byte i
    for ((i = 0; i < ${#value}; ++i)); do
        # Bash 3.2 对高位字节使用有符号字符，限制为一个字节。
        printf -v byte '%d' "'${value:i:1}"
        printf -v byte '%02x' "$((byte & 255))"
        result+=$byte
    done
    printf '%s' "$result"
}

_affected_unhex() {
    local value=$1 escaped= i
    for ((i = 0; i < ${#value}; i += 2)); do
        escaped+="\\x${value:i:2}"
    done
    printf -v affected_path '%b' "$escaped"
}

_affected_oid() {
    [[ $1 =~ ^([a-f0-9]{40}|[a-f0-9]{64})$ ]]
}

# 空字段为命令成功完成的标记。合法 Git 记录的字段始终非空。
_affected_nul_git() {
    _affected_git "$@" && printf '\0'
}

_affected_check_index() {
    local entry ended=0
    while IFS= read -r -d '' entry; do
        case $entry in
            '') ended=1; break ;;
            'H '?*) ;;
            'M '?*) _affected_fail 'unresolved conflicts'; return 2 ;;
            [Sa-z]' '?*)
                _affected_fail 'index hides worktree changes (assume-unchanged or skip-worktree)'
                return 2
                ;;
            *) _affected_fail 'invalid index record'; return 2 ;;
        esac
    done
    if [[ $ended != 1 ]] || IFS= read -r -d '' entry || [[ -n $entry ]]; then
        _affected_fail 'invalid index boundary'
    fi
}

_affected_diff_rows() {
    local header path ended=0 raw
    raw='^:(000000|100644|100755|120000|160000) (000000|100644|100755|120000|160000) ([a-f0-9]+) ([a-f0-9]+) ([AMDT])$'
    while IFS= read -r -d '' header; do
        if [[ -z $header ]]; then ended=1; break; fi
        if [[ ! $header =~ $raw ]] ||
            [[ ${#BASH_REMATCH[3]} != "$1" || ${#BASH_REMATCH[4]} != "$1" ]] ||
            ! IFS= read -r -d '' path || [[ -z $path ]]; then
            _affected_fail 'invalid raw diff record'
            return 2
        fi
        case "${BASH_REMATCH[5]}:${BASH_REMATCH[1]}:${BASH_REMATCH[2]}" in
            A:000000:000000|A:1*:*|D:000000:*|D:*:1*|[MT]:000000:*|[MT]:*:000000)
                _affected_fail 'inconsistent raw diff modes'
                return 2
                ;;
        esac
        printf '%s %s %s %s %s %s\n' "$(_affected_hex "$path")" \
            "${BASH_REMATCH[5]}" "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" \
            "${BASH_REMATCH[3]}" "${BASH_REMATCH[4]}"
    done
    if [[ $ended != 1 ]] || IFS= read -r -d '' header || [[ -n $header ]]; then
        _affected_fail 'invalid raw diff boundary'
    fi
}

_affected_untracked_rows() {
    local path ended=0 status
    while IFS= read -r -d '' path; do
        if [[ -z $path ]]; then ended=1; break; fi
        status=U
        if [[ $path == */ ]]; then
            path=${path%/}
            status=S
        elif [[ -L $path || ( -e $path && ! -f $path ) ]]; then
            status=T
        elif [[ ! -f $path ]]; then
            _affected_fail 'untracked path disappeared during snapshot'
            return 2
        fi
        printf '%s %s\n' "$(_affected_hex "$path")" "$status"
    done
    if [[ $ended != 1 ]] || IFS= read -r -d '' path || [[ -n $path ]]; then
        _affected_fail 'invalid untracked path boundary'
    fi
}

_affected_normalized_blob() {
    local path=$1 blob
    blob=$(_affected_git hash-object "--path=$path" -- "$path") || return 2
    _affected_oid "$blob" || { _affected_fail 'invalid blob ID'; return 2; }
    printf '%s' "$blob"
}

_affected_recreated_mode() {
    local path=$1 permission filemode
    filemode=$(_affected_git config --type=bool --default true --get core.filemode) || return 2
    case $filemode in
        false) printf '100644'; return ;;
        true) ;;
        *) _affected_fail 'invalid core.filemode'; return 2 ;;
    esac
    # Git 使用所有者的执行位。GNU 与 BSD stat 的参数不同。
    permission=$(stat -c '%a' "./$path" 2>/dev/null) ||
        permission=$(stat -f '%Lp' "./$path") || return 2
    [[ $permission =~ ^[0-7]{3,4}$ ]] || { _affected_fail 'invalid file mode'; return 2; }
    if ((8#$permission & 0100)); then printf '100755'; else printf '100644'; fi
}

_affected_net_row() {
    local hex=$1 status=$2 old_mode=$3 new_mode=$4 old_blob=$5 new_blob=$6 extra=$7
    local affected_path= mode blob
    if [[ $old_mode == 160000 || $new_mode == 160000 || $extra == S ]]; then
        status=S
    elif [[ $old_mode == 120000 || $new_mode == 120000 || $extra == T ]]; then
        status=T
    elif [[ -n $extra ]]; then
        [[ $status == D && $extra == U ]] || {
            _affected_fail 'inconsistent entries for one path'
            return 2
        }
        _affected_unhex "$hex"
        mode=$(_affected_recreated_mode "$affected_path") || return 2
        blob=$(_affected_normalized_blob "$affected_path") || return 2
        if [[ $mode == "$old_mode" && $blob == "$old_blob" ]]; then return 0; fi
        status=M
    elif [[ $status == M && $old_mode == "$new_mode" && $new_blob =~ ^0+$ ]]; then
        # 暂存内容可能与基线不同，实际磁盘内容已经恢复。
        _affected_unhex "$hex"
        blob=$(_affected_normalized_blob "$affected_path") || return 2
        if [[ $blob == "$old_blob" ]]; then return 0; fi
    elif [[ $status == D ]]; then
        _affected_unhex "$hex"
        if [[ -L $affected_path || ( -e $affected_path && ! -f $affected_path ) ]]; then
            status=T
        fi
    fi
    printf '%s\t%s\n' "$status" "$hex"
}

get_affected_snapshot() (
    set -o pipefail
    export LC_ALL=C
    # Git for Windows 接收仓库相对路径，禁止 MSYS 对 Git 参数做路径转换。
    export MSYS2_ARG_CONV_EXCL='*'
    local root=$1 tier=$2 base head branch strategy object_type diff_rows others rows
    local hex status old_mode new_mode old_blob new_blob record output
    local previous= previous_status= previous_old_mode= previous_new_mode=
    local previous_old_blob= previous_new_blob= extra= count=0
    [[ $# == 2 || $# == 3 ]] || { _affected_fail 'invalid snapshot arguments'; return 2; }
    [[ $tier == fast || $tier == precommit ]] || { _affected_fail 'invalid tier'; return 2; }
    cd -- "$root" || return 2
    head=$(_affected_git rev-parse --verify --end-of-options 'HEAD^{commit}') || return 2
    _affected_oid "$head" || { _affected_fail 'invalid HEAD ID'; return 2; }
    if branch=$(_affected_git symbolic-ref --quiet HEAD); then
        [[ $branch == refs/* ]] || { _affected_fail 'invalid symbolic HEAD'; return 2; }
        branch=$(_affected_hex "$branch")
    elif [[ $? == 1 ]]; then
        branch=detached
    else
        return 2
    fi
    if [[ $# == 3 ]]; then
        [[ -n $3 && $3 != -* && $3 != *..* ]] || { _affected_fail 'invalid base revision'; return 2; }
        base=$(_affected_git rev-parse --verify --end-of-options "$3^{commit}") || return 2
        strategy=explicit
    elif [[ $tier == precommit ]]; then
        base=$(_affected_git merge-base --all refs/heads/main "$head") || {
            _affected_fail 'main and HEAD have no usable merge base'
            return 2
        }
        strategy=merge-base
    else
        base=$head
        strategy=head
    fi
    [[ ${#base} == "${#head}" ]] && _affected_oid "$base" || {
        _affected_fail 'expected one base commit'
        return 2
    }

    if [[ $strategy == explicit ]]; then
        # rev:path 中的 ^{commit} 可能是路径的一部分。
        object_type=$(_affected_git cat-file -t "$base") || return 2
        [[ $object_type == commit ]] || { _affected_fail 'base object is not a commit'; return 2; }
    fi
    _affected_nul_git ls-files -v -z | _affected_check_index || return 2
    diff_rows=$(_affected_nul_git diff --no-ext-diff --no-textconv --no-renames \
        --ignore-submodules=none --raw --no-abbrev -z "$base" -- |
        _affected_diff_rows "${#head}") || return 2
    others=$(_affected_nul_git ls-files --others --exclude-standard -z |
        _affected_untracked_rows) || return 2
    rows=$(printf '%s\n%s\n' "$diff_rows" "$others" | sort) || return 2

    output=$(printf 'v1\t%s\t%s\t%s\t%s' "$branch" "$head" "$strategy" "$base")
    # C 排序后的十六进制顺序与原始字节顺序相同。空行刷新最后一条记录。
    while IFS=' ' read -r hex status old_mode new_mode old_blob new_blob; do
        if [[ -n $previous && $hex != "$previous" ]]; then
            record=$(_affected_net_row "$previous" "$previous_status" "$previous_old_mode" \
                "$previous_new_mode" "$previous_old_blob" "$previous_new_blob" "$extra") || return 2
            if [[ -n $record ]]; then
                output+=$'\n'"$record"
                ((count += 1))
            fi
            extra=
        fi
        if [[ -z $hex ]]; then
            previous=
        elif [[ $hex == "$previous" ]]; then
            [[ -n $previous_old_mode && -z $old_mode && -z $extra ]] ||
                { _affected_fail 'duplicate Git record'; return 2; }
            extra=$status
        else
            previous=$hex previous_status=$status previous_old_mode=$old_mode
            previous_new_mode=$new_mode previous_old_blob=$old_blob previous_new_blob=$new_blob
        fi
    done <<< "$rows"$'\n'
    printf '%s\nend\t%s\n' "$output" "$count"
)

print_affected_snapshot_summary() {
    local tier=$1 snapshot=$2 version branch head strategy base_oid
    IFS=$'\t' read -r version branch head strategy base_oid <<< "${snapshot%%$'\n'*}"
    printf '%s | %s %s | %s 个变更\n' "$tier" "$strategy" "$base_oid" "${snapshot##*$'\t'}"
}

test_affected_docs_only() (
    set -o pipefail
    export LC_ALL=C
    local snapshot=$2 manifest entry prefixes=() hex status previous= count=0
    local prefix found valid=1 trailer=0 oid='([a-f0-9]{40}|[a-f0-9]{64})' header row
    manifest=${BASH_SOURCE[0]%/*}/../cmake/Testing/AffectedDocs.txt
    [[ -r $manifest && -s $manifest ]] || { _affected_fail 'missing documentation whitelist'; return 2; }
    # 字节范围检查也能发现 read 会忽略的 NUL。
    local invalid
    invalid=$(tr -d 'a-zA-Z0-9_./\r\n-' < "$manifest" | od -An -tx1) || return 2
    [[ -z $invalid ]] || { _affected_fail 'invalid documentation whitelist'; return 2; }
    while IFS= read -r entry || [[ -n $entry ]]; do
        entry=${entry%$'\r'}
        if [[ $entry != README.md && $entry != docs/* && $entry != wiki/* ]] ||
            [[ $entry != */ && $entry != *.md ]] ||
            [[ $entry == *//* || /$entry/ == */./* || /$entry/ == */../* || $entry == *$'\r'* ]]; then
            _affected_fail 'invalid documentation whitelist entry'
            return 2
        fi
        hex=$(_affected_hex "$entry")
        for prefix in ${prefixes[@]+"${prefixes[@]}"}; do
            [[ $prefix != "$hex" && $prefix != "$hex/" ]] ||
                { _affected_fail 'duplicate documentation whitelist entry'; return 2; }
        done
        [[ $entry != */ ]] || hex+=/
        prefixes+=("$hex")
    done < "$manifest"
    header="^v1"$'\t'"(detached|([a-f0-9]{2})+)"$'\t'"$oid"$'\t'"(head|merge-base|explicit)"$'\t'"$oid$"
    row='^([AMDTUS])'$'\t''(([a-f0-9]{2})+)$'
    {
        IFS= read -r entry && [[ $entry =~ $header ]] ||
            { _affected_fail 'invalid snapshot header'; return 2; }
        while IFS= read -r entry; do
            if [[ $trailer == 0 && $entry == end$'\t'"$count" ]]; then
                trailer=1
                continue
            fi
            if [[ $trailer != 0 || ! $entry =~ $row ]]; then
                _affected_fail 'invalid snapshot record'
                return 2
            fi
            status=${BASH_REMATCH[1]} hex=${BASH_REMATCH[2]}
            if [[ $hex < $previous || $hex == "$previous" ]]; then
                _affected_fail 'unordered or duplicate snapshot path'
                return 2
            fi
            ((count += 1))
            previous=$hex
            found=0
            if [[ $status != T && $status != S && $hex == *2e6d64 ]]; then
                for prefix in "${prefixes[@]}"; do
                    if [[ $hex == "$prefix" || ( $prefix == */ && $hex == "${prefix%/}"* ) ]]; then
                        found=1
                        break
                    fi
                done
            fi
            [[ $found == 1 ]] || valid=0
        done
    } <<< "$snapshot"
    [[ $trailer == 1 ]] || { _affected_fail 'missing snapshot trailer'; return 2; }
    [[ $valid == 1 ]]
)
