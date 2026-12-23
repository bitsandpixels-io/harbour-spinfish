#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_NAME="harbour-music-assistant"
APP_BIN="/usr/bin/${APP_NAME}"
APP_DESKTOP="/usr/share/applications/${APP_NAME}.desktop"
COREDUMP_REMOTE_DIR="/var/cache/core-dumps"
DEBUG_BUILD_DIR="${DEBUG_BUILD_DIR:-${ROOT_DIR}/build/debug-i486}"
CRASHDUMP_LOCAL_DIR="${CRASHDUMP_LOCAL_DIR:-${ROOT_DIR}/build/crashdumps}"

detect_sfdk() {
    if [[ -n "${SFDK_BIN:-}" && -x "${SFDK_BIN}" ]]; then
        echo "${SFDK_BIN}"
        return 0
    fi
    if command -v sfdk >/dev/null 2>&1; then
        command -v sfdk
        return 0
    fi
    local candidates=(
        "${HOME}/Applications/SailfishOS/bin/sfdk"
        "${HOME}/SailfishOS/bin/sfdk"
    )
    for c in "${candidates[@]}"; do
        if [[ -x "$c" ]]; then
            echo "$c"
            return 0
        fi
    done
    echo "Error: Could not find sfdk binary. Set SFDK_BIN=/path/to/sfdk" >&2
    return 1
}

SFDK="$(detect_sfdk)"
SDK_ROOT="$(cd "$(dirname "${SFDK}")/.." && pwd)"

detect_emulator_name() {
    if [[ -n "${EMULATOR_NAME:-}" ]]; then
        echo "${EMULATOR_NAME}"
        return 0
    fi
    local name
    name="$("${SFDK}" device list 2>/dev/null \
        | sed -n 's/^#[0-9]\+ "\(.*\)"$/\1/p' \
        | grep -i "Emulator" \
        | head -n 1 || true)"
    if [[ -z "${name}" ]]; then
        echo "Error: No Sailfish OS emulator device found via 'sfdk device list'." >&2
        return 1
    fi
    echo "${name}"
}

detect_emulator_ssh() {
    local dev_info
    dev_info="$("${SFDK}" device list 2>/dev/null || true)"

    SSH_HOST="${EMULATOR_SSH_HOST:-127.0.0.1}"
    SSH_PORT="${EMULATOR_SSH_PORT:-2223}"
    SSH_USER="${EMULATOR_SSH_USER:-defaultuser}"
    SSH_KEY="${EMULATOR_SSH_KEY:-}"

    local parsed_line parsed_key
    parsed_line="$(echo "${dev_info}" | grep -E "emulator[[:space:]]" | head -n 1 || true)"
    if [[ -n "${parsed_line}" ]]; then
        local user_host_port
        user_host_port="$(echo "${parsed_line}" | awk '{print $NF}')"
        if [[ "${user_host_port}" == *@*:* ]]; then
            SSH_USER="${user_host_port%%@*}"
            local host_port="${user_host_port#*@}"
            SSH_HOST="${host_port%%:*}"
            SSH_PORT="${host_port##*:}"
        fi
    fi

    if [[ -z "${SSH_KEY}" ]]; then
        parsed_key="$(echo "${dev_info}" | sed -n 's/^[[:space:]]*private-key:[[:space:]]*//p' | head -n 1 || true)"
        if [[ -n "${parsed_key}" ]]; then
            SSH_KEY="${parsed_key/#\~/${HOME}}"
        else
            SSH_KEY="${SDK_ROOT}/vmshare/ssh/private_keys/sdk"
        fi
    fi

    if [[ ! -f "${SSH_KEY}" ]]; then
        echo "Error: Emulator SSH private key not found at '${SSH_KEY}'." >&2
        return 1
    fi
}

detect_debug_target() {
    if [[ -n "${SFOS_DEBUG_TARGET:-}" ]]; then
        echo "${SFOS_DEBUG_TARGET}"
        return 0
    fi
    local sfos_ver="${SFOS_VERSION:-}"
    if [[ -z "${sfos_ver}" ]]; then
        sfos_ver="$(
            "${SFDK}" tools list 2>/dev/null \
                | sed -n 's/.*SailfishOS-\([0-9][0-9.]*\)-.*/\1/p' \
                | sort -V \
                | head -n 1
        )"
    fi
    if [[ -z "${sfos_ver}" ]]; then
        echo "Error: Could not detect Sailfish OS SDK target via 'sfdk tools list'." >&2
        return 1
    fi

    local base_target="SailfishOS-${sfos_ver}-i486"
    local snap_list
    snap_list="$("${SFDK}" tools list -s 2>/dev/null || true)"
    # sfdk debug refuses a base target that has snapshots; pick its .default snapshot.
    if echo "${snap_list}" | grep -q "${base_target}\.default\b"; then
        echo "${base_target}.default"
    else
        echo "${base_target}"
    fi
}

ensure_emulator_running() {
    local running
    running="$("${SFDK}" emulator status 2>/dev/null | sed -n 's/^running:[[:space:]]*//p' | head -n 1 || true)"
    if [[ "${running}" != "yes" ]]; then
        echo "=== Starting Sailfish OS Emulator ==="
        "${SFDK}" emulator start
    fi
}

# POSIX-safe single-quoting for arguments passed to remote BusyBox sh.
posix_quote() {
    printf "'%s'" "${1//\'/\'\\\'\'}"
}

ssh_exec() {
    local user="$1"
    shift
    local tty_args=()
    if [[ "${SSH_FORCE_TTY:-0}" == "1" ]]; then
        tty_args+=("-t")
    fi
    ssh "${tty_args[@]}" \
        -i "${SSH_KEY}" \
        -o BatchMode=yes \
        -o StrictHostKeyChecking=no \
        -o UserKnownHostsFile=/dev/null \
        -o LogLevel=ERROR \
        -o ConnectTimeout=10 \
        -o ServerAliveInterval=15 \
        -p "${SSH_PORT}" \
        "${user}@${SSH_HOST}" "$@"
}

ssh_exec_argv() {
    local user="$1"
    shift
    local cmd=""
    local arg
    for arg in "$@"; do
        cmd="${cmd:+$cmd }$(posix_quote "${arg}")"
    done
    ssh_exec "${user}" "${cmd}"
}

scp_from_root() {
    local remote_path="$1"
    local local_path="$2"
    ssh_exec_argv root cat "${remote_path}" > "${local_path}"
}

usage() {
    cat <<'EOF'
Usage: scripts/sfdk-debug.sh <command> [options]

Commands:
  setup                           Configure SFDK device, emulator crashdump capture,
                                  GDB/QML stacktrace tools, and persistent journald
  build [--no-qml-debug]          Build debug RPMs (+ -debuginfo, -debugsource)
  deploy [--no-build] [--no-qml-debug]
                                  Build (if needed) and install debug RPMs on emulator
  run [--direct] [--no-journal] [--verbose]
                                  Launch app on emulator and stream its journal output
  journal [--all] [--no-follow] [-n <lines>] [--since <spec>]
                                  Stream systemd journal from the emulator
  gdb start [-- <gdb-args>]       Launch app under gdbserver via 'sfdk debug start'
  gdb attach [pid] [-- <gdb-args>]
                                  Attach 'sfdk debug' to running app (auto-detects PID)
  gdb load-core [core] [--host] [-- <gdb-args>]
                                  Debug a captured core dump (emulator gdb by default,
                                  or --host for 'sfdk debug load-core')
  crashdumps list                 List crashdumps in /var/cache/core-dumps on emulator
  crashdumps pull [dir]           Download and extract crashdumps to host directory
  crashdumps inspect [file]       Print summary and stacktrace of latest/given .rcore.lzo
  crashdumps clear                Remove captured crashdumps from emulator
  status                          Show emulator, SFDK, crashdump, and journal status

Environment overrides:
  SFDK_BIN            Path to sfdk binary (auto-detected if unset)
  EMULATOR_NAME       SFDK device name (default: auto-detected emulator)
  SFOS_VERSION        Sailfish OS target version (default: oldest installed)
  DEBUG_BUILD_DIR     Shadow build dir for debug RPMs (default: build/debug-i486)
  CRASHDUMP_LOCAL_DIR Local dir for pulled crashdumps (default: build/crashdumps)
EOF
}

cmd_setup() {
    local emu_name
    emu_name="$(detect_emulator_name)"
    detect_emulator_ssh
    ensure_emulator_running

    echo "=== Configuring global sfdk default device: ${emu_name} ==="
    "${SFDK}" config --global --push device "${emu_name}"

    echo "=== Installing crashdump and GDB tools on emulator ==="
    ssh_exec root sh -s <<'REMOTE_PKGS'
set -eu
missing=""
for pkg in sp-rich-core sp-rich-core-postproc gdb gdb-qml-stacktrace gdb-gdbserver; do
    if ! rpm -q "${pkg}" >/dev/null 2>&1; then
        missing="${missing} ${pkg}"
    fi
done
if [ -n "${missing}" ]; then
    echo "Installing:${missing}"
    pkcon -y install ${missing} < /dev/null
else
    echo "All required debugging packages already installed."
fi
REMOTE_PKGS

    echo "=== Configuring systemd-journald and rich-core crashdump capture ==="
    ssh_exec root sh -s <<'REMOTE_CONF'
set -eu

mkdir -p /etc/systemd/journald.conf.d
cat <<'EOF' > /etc/systemd/journald.conf.d/99-debug.conf
[Journal]
Storage=persistent
SystemMaxUse=100M
RuntimeMaxUse=32M
RateLimitIntervalSec=0
RateLimitBurst=0
MaxLevelStore=debug
EOF

if ! id -nG defaultuser | tr ' ' '\n' | grep -qx "systemd-journal"; then
    usermod -aG systemd-journal defaultuser
fi

systemctl restart systemd-journald

mkdir -p /home/defaultuser/.config/crash-reporter-settings
cat <<'EOF' > /home/defaultuser/.config/crash-reporter-settings/crash-reporter-privacy.conf
coredumping=true
privacy-notice-accepted=true
INCLUDE_CORE=true
REDUCE_CORE=false
INCLUDE_SYSLOG=true
INCLUDE_PKGLIST=true
INCLUDE_STACK_TRACE=true
KEEP_UNSTRIPPED_CORE=true
EOF
chown -R defaultuser:defaultuser /home/defaultuser/.config/crash-reporter-settings

mkdir -p /var/cache/core-dumps
chmod 1777 /var/cache/core-dumps

if [ -f /usr/lib/sysctl.d/sp-rich-core.conf ]; then
    sysctl -p /usr/lib/sysctl.d/sp-rich-core.conf >/dev/null
fi

echo "core_pattern:  $(cat /proc/sys/kernel/core_pattern)"
echo "suid_dumpable: $(cat /proc/sys/fs/suid_dumpable)"
journalctl --disk-usage
REMOTE_CONF

    echo "=== Verifying defaultuser journalctl access ==="
    ssh_exec "${SSH_USER}" "journalctl -n 1 --no-pager >/dev/null && echo 'defaultuser journalctl access: OK'"
}

cmd_build() {
    local qml_debug=1
    while [[ $# -gt 0 ]]; do
        case "$1" in
            --no-qml-debug)
                qml_debug=0
                shift
                ;;
            *)
                echo "Error: Unknown build option '$1'" >&2
                exit 1
                ;;
        esac
    done

    local target
    target="$(detect_debug_target)"
    mkdir -p "${DEBUG_BUILD_DIR}"

    echo "=== Building debug RPMs (${target}) in ${DEBUG_BUILD_DIR} ==="
    local extra_rpm_args=()
    if [[ "${qml_debug}" == "1" ]]; then
        extra_rpm_args+=("--" "--with" "debug")
    fi

    (
        cd "${DEBUG_BUILD_DIR}"
        "${SFDK}" -c no-fix-version -c "target=${target}" build -d "${ROOT_DIR}" "${extra_rpm_args[@]}"
        ls -lh RPMS/*.rpm
    )
}

cmd_deploy() {
    local do_build=1
    local build_args=()
    while [[ $# -gt 0 ]]; do
        case "$1" in
            --no-build)
                do_build=0
                shift
                ;;
            --no-qml-debug)
                build_args+=("$1")
                shift
                ;;
            *)
                echo "Error: Unknown deploy option '$1'" >&2
                exit 1
                ;;
        esac
    done

    if [[ "${do_build}" == "1" ]]; then
        cmd_build "${build_args[@]}"
    fi

    if [[ ! -d "${DEBUG_BUILD_DIR}/RPMS" ]]; then
        echo "Error: No RPMS directory at ${DEBUG_BUILD_DIR}/RPMS. Run 'build' first." >&2
        exit 1
    fi

    local emu_name target
    emu_name="$(detect_emulator_name)"
    target="$(detect_debug_target)"
    detect_emulator_ssh
    ensure_emulator_running

    echo "=== Deploying debug RPMs to ${emu_name} ==="
    ssh_exec root "rm -f /home/${SSH_USER}/RPMS/${APP_NAME}*.rpm"
    (
        cd "${DEBUG_BUILD_DIR}"
        "${SFDK}" -c "device=${emu_name}" -c "target=${target}" deploy --manual --debug
    )
    ssh_exec root "rpm -Uvh --replacepkgs /home/${SSH_USER}/RPMS/${APP_NAME}*.rpm"
}

cmd_journal() {
    local follow=1
    local all=0
    local lines=50
    local since=""

    while [[ $# -gt 0 ]]; do
        case "$1" in
            --all)
                all=1
                shift
                ;;
            --no-follow)
                follow=0
                shift
                ;;
            -n|--lines)
                lines="$2"
                shift 2
                ;;
            --since)
                since="$2"
                shift 2
                ;;
            *)
                echo "Error: Unknown journal option '$1'" >&2
                exit 1
                ;;
        esac
    done

    detect_emulator_ssh
    ensure_emulator_running

    local jargs=("--no-pager" "-n" "${lines}" "-o" "short-precise")
    if [[ "${follow}" == "1" ]]; then
        jargs+=("-f")
    fi
    if [[ -n "${since}" ]]; then
        jargs+=("--since" "${since}")
    fi
    if [[ "${all}" == "0" ]]; then
        jargs+=(
            "SYSLOG_IDENTIFIER=${APP_NAME}"
            "+" "SYSLOG_IDENTIFIER=sailjail"
            "+" "SYSLOG_IDENTIFIER=sailjaild"
            "+" "SYSLOG_IDENTIFIER=rich-core-dumper"
            "+" "SYSLOG_IDENTIFIER=logger"
        )
    fi

    if [[ -t 1 && "${follow}" == "1" ]]; then
        SSH_FORCE_TTY=1
    fi
    echo "=== Streaming journal from ${SSH_HOST}:${SSH_PORT} (Ctrl+C to stop) ==="
    ssh_exec_argv "${SSH_USER}" journalctl "${jargs[@]}"
}

cmd_run() {
    local direct=0
    local follow_journal=1
    local verbose=0

    while [[ $# -gt 0 ]]; do
        case "$1" in
            --direct)
                direct=1
                shift
                ;;
            --no-journal)
                follow_journal=0
                shift
                ;;
            --verbose)
                verbose=1
                shift
                ;;
            *)
                echo "Error: Unknown run option '$1'" >&2
                exit 1
                ;;
        esac
    done

    detect_emulator_ssh
    ensure_emulator_running

    local since_ts
    since_ts="$(ssh_exec "${SSH_USER}" "date '+%Y-%m-%d %H:%M:%S'")"

    echo "=== Launching ${APP_NAME} on emulator ==="
    ssh_exec_argv "${SSH_USER}" sh -s -- "${direct}" "${verbose}" "${APP_BIN}" "${APP_DESKTOP}" <<'REMOTE_RUN'
set -eu
direct="$1"
verbose="$2"
app_bin="$3"
app_desktop="$4"

pkill -f "^${app_bin}" >/dev/null 2>&1 || true
systemctl --user stop harbour-music-assistant-debug.service >/dev/null 2>&1 || true
sleep 0.3

export DBUS_SESSION_BUS_ADDRESS="unix:path=/run/user/$(id -u)/dbus/user_bus_socket"
export XDG_RUNTIME_DIR="/run/user/$(id -u)"
export WAYLAND_DISPLAY="../../display/wayland-0"

systemd_env=""
if [ "${verbose}" = "1" ]; then
    systemd_env="--setenv=QT_LOGGING_RULES=default.debug=true;qt.qml.connections.warning=true"
fi

if [ "${direct}" = "1" ]; then
    systemd-run --user --no-block --collect --unit=harbour-music-assistant-debug \
        --setenv=DBUS_SESSION_BUS_ADDRESS="${DBUS_SESSION_BUS_ADDRESS}" \
        --setenv=XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR}" \
        --setenv=WAYLAND_DISPLAY="${WAYLAND_DISPLAY}" \
        ${systemd_env} \
        "${app_bin}" >/dev/null
else
    systemd-run --user --no-block --collect --unit=harbour-music-assistant-debug \
        --setenv=DBUS_SESSION_BUS_ADDRESS="${DBUS_SESSION_BUS_ADDRESS}" \
        --setenv=XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR}" \
        --setenv=WAYLAND_DISPLAY="${WAYLAND_DISPLAY}" \
        ${systemd_env} \
        sailjail -p "${app_desktop}" "${app_bin}" >/dev/null
fi

sleep 1.5
if pgrep -f "^${app_bin}" >/dev/null 2>&1; then
    echo "Running PID(s): $(pgrep -f "^${app_bin}" | tr '\n' ' ')"
else
    echo "Warning: harbour-music-assistant is not running after launch; check journal/crashdumps." >&2
fi
REMOTE_RUN

    if [[ "${follow_journal}" == "1" ]]; then
        cmd_journal --since "${since_ts}" -n 100
    fi
}

cmd_gdb() {
    local mode="${1:-}"
    if [[ -z "${mode}" ]]; then
        echo "Error: gdb requires subcommand: start | attach [pid] | load-core [core-file]" >&2
        exit 1
    fi
    shift

    local target emu_name
    target="$(detect_debug_target)"
    emu_name="$(detect_emulator_name)"
    detect_emulator_ssh
    ensure_emulator_running

    if [[ ! -x "${DEBUG_BUILD_DIR}/${APP_NAME}" ]]; then
        echo "Error: Debug binary not found at ${DEBUG_BUILD_DIR}/${APP_NAME}. Run 'build' first." >&2
        exit 1
    fi

    local use_host=0
    local pos_args=()
    local extra_gdb=()
    while [[ $# -gt 0 ]]; do
        case "$1" in
            --host)
                use_host=1
                shift
                ;;
            --)
                shift
                extra_gdb=("$@")
                break
                ;;
            *)
                pos_args+=("$1")
                shift
                ;;
        esac
    done

    local gdb_args_str=""
    local arg
    for arg in "${extra_gdb[@]}"; do
        gdb_args_str="${gdb_args_str:+$gdb_args_str }$(posix_quote "${arg}")"
    done

    case "${mode}" in
        start)
            local init_cmds="-ex 'set exec-file-mismatch warn' -ex 'set env XDG_RUNTIME_DIR=/run/user/100000' -ex 'set env WAYLAND_DISPLAY=../../display/wayland-0' -ex 'set env DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/100000/dbus/user_bus_socket'"
            if [[ -n "${gdb_args_str}" ]]; then
                init_cmds="${init_cmds} ${gdb_args_str}"
            fi
            (
                cd "${DEBUG_BUILD_DIR}"
                exec "${SFDK}" -c "device=${emu_name}" -c "target=${target}" \
                    debug start --gdb-args "${init_cmds}" "${APP_BIN}"
            )
            ;;
        attach)
            local pid="${pos_args[0]:-}"
            if [[ -z "${pid}" ]]; then
                pid="$(ssh_exec "${SSH_USER}" "pgrep -fo '^${APP_BIN}' || true")"
                if [[ -z "${pid}" ]]; then
                    echo "Error: ${APP_NAME} is not currently running on emulator." >&2
                    exit 1
                fi
                echo "=== Attaching to ${APP_NAME} PID ${pid} ==="
            fi
            local attach_cmds="-ex 'set exec-file-mismatch warn'"
            if [[ -n "${gdb_args_str}" ]]; then
                attach_cmds="${attach_cmds} ${gdb_args_str}"
            fi
            (
                cd "${DEBUG_BUILD_DIR}"
                exec "${SFDK}" -c "device=${emu_name}" -c "target=${target}" \
                    debug attach --gdb-args "${attach_cmds}" "${APP_BIN}" "${pid}"
            )
            ;;
        load-core)
            local core_file="${pos_args[0]:-}"
            if [[ -z "${core_file}" ]]; then
                core_file="$(ssh_exec root "ls -1t '${COREDUMP_REMOTE_DIR}'/*.core.in 2>/dev/null | head -n 1 || true")"
                if [[ -z "${core_file}" ]]; then
                    echo "Error: No .core.in files found in ${COREDUMP_REMOTE_DIR} on emulator." >&2
                    exit 1
                fi
                echo "=== Loading latest core dump: ${core_file} ==="
            fi

            if [[ "${use_host}" == "1" ]]; then
                local extra_opt=()
                if [[ -n "${gdb_args_str}" ]]; then
                    extra_opt=("--gdb-args" "${gdb_args_str}")
                fi
                (
                    cd "${DEBUG_BUILD_DIR}"
                    exec "${SFDK}" -c "device=${emu_name}" -c "target=${target}" \
                        debug load-core "${extra_opt[@]}" "${APP_BIN}" "${core_file}"
                )
            else
                if [[ -t 1 ]]; then
                    SSH_FORCE_TTY=1
                fi
                ssh_exec_argv root gdb "${extra_gdb[@]}" "${APP_BIN}" "${core_file}"
            fi
            ;;
        *)
            echo "Error: Unknown gdb subcommand '${mode}'" >&2
            exit 1
            ;;
    esac
}

cmd_crashdumps() {
    local sub="${1:-list}"
    shift || true

    detect_emulator_ssh
    ensure_emulator_running

    case "${sub}" in
        list)
            echo "=== Crashdumps in ${COREDUMP_REMOTE_DIR} on emulator ==="
            ssh_exec root "ls -lh '${COREDUMP_REMOTE_DIR}'"
            ;;
        clear)
            echo "=== Clearing ${COREDUMP_REMOTE_DIR} on emulator ==="
            ssh_exec root "rm -f '${COREDUMP_REMOTE_DIR}'/*.rcore.lzo '${COREDUMP_REMOTE_DIR}'/*.core.in '${COREDUMP_REMOTE_DIR}'/*.tmp"
            ;;
        inspect)
            local target_file="${1:-}"
            if [[ -z "${target_file}" ]]; then
                target_file="$(ssh_exec root "ls -1t '${COREDUMP_REMOTE_DIR}'/*.rcore.lzo 2>/dev/null | head -n 1 || true")"
                if [[ -z "${target_file}" ]]; then
                    echo "No .rcore.lzo crashdumps found in ${COREDUMP_REMOTE_DIR}."
                    return 0
                fi
            fi
            echo "=== Inspecting ${target_file} ==="
            ssh_exec_argv root sh -s -- "${target_file}" <<'REMOTE_INSPECT'
set -eu
rcore="$1"
tmpdir="$(mktemp -d /tmp/rcore-inspect.XXXXXX)"
trap 'rm -rf "${tmpdir}"' EXIT
rmdir "${tmpdir}"
/usr/bin/rich-core-extract "${rcore}" "${tmpdir}" >/dev/null

echo "--- Metadata ---"
for f in date exe exe-package cmdline software_version; do
    if [ -f "${tmpdir}/${f}" ]; then
        printf "%-18s: %s\n" "${f}" "$(tr '\n' ' ' < "${tmpdir}/${f}")"
    fi
done

if [ -f "${tmpdir}/stacktrace" ]; then
    echo ""
    echo "--- Stacktrace (filtered missing-debuginfo noise) ---"
    grep -v -E "^(Missing separate debuginfo|Try: zypper install)" "${tmpdir}/stacktrace" | head -n 120
fi

if [ -f "${tmpdir}/journalctl" ]; then
    echo ""
    echo "--- Journal entries for harbour-music-assistant / rich-core ---"
    grep -E "harbour-music-assistant|rich-core|sailjail" "${tmpdir}/journalctl" | tail -n 40 || true
fi
REMOTE_INSPECT
            ;;
        pull)
            local out_dir="${1:-${CRASHDUMP_LOCAL_DIR}}"
            mkdir -p "${out_dir}"
            local remote_files
            mapfile -t remote_files < <(ssh_exec root "ls -1t '${COREDUMP_REMOTE_DIR}'/*.rcore.lzo '${COREDUMP_REMOTE_DIR}'/*.core.in 2>/dev/null || true")
            if [[ ${#remote_files[@]} -eq 0 ]]; then
                echo "No crashdumps found in ${COREDUMP_REMOTE_DIR}."
                return 0
            fi

            for rf in "${remote_files[@]}"; do
                local base
                base="$(basename "${rf}")"
                echo "Pulling ${base} -> ${out_dir}/${base}"
                scp_from_root "${rf}" "${out_dir}/${base}"

                if [[ "${base}" == *.rcore.lzo ]]; then
                    local stem="${base%.rcore.lzo}"
                    local local_extract_dir="${out_dir}/${stem}"
                    rm -rf "${local_extract_dir}"
                    mkdir -p "${local_extract_dir}"
                    echo "Extracting ${base} -> ${local_extract_dir}/"
                    ssh_exec_argv root sh -s -- "${rf}" <<'REMOTE_EXTRACT' | tar -C "${local_extract_dir}" -xf -
set -eu
rcore="$1"
tmpdir="$(mktemp -d /tmp/rcore-pull.XXXXXX)"
trap 'rm -rf "${tmpdir}"' EXIT
rmdir "${tmpdir}"
/usr/bin/rich-core-extract "${rcore}" "${tmpdir}" >/dev/null
tar -C "${tmpdir}" -cf - .
REMOTE_EXTRACT
                fi
            done
            echo "=== Pulled ${#remote_files[@]} crashdump file(s) to ${out_dir} ==="
            ;;
        *)
            echo "Error: Unknown crashdumps subcommand '${sub}'" >&2
            exit 1
            ;;
    esac
}

cmd_status() {
    local emu_name target
    emu_name="$(detect_emulator_name)"
    target="$(detect_debug_target)"
    detect_emulator_ssh

    echo "SFDK binary:       ${SFDK}"
    echo "Emulator device:   ${emu_name}"
    echo "Debug target:      ${target}"
    echo "Debug build dir:   ${DEBUG_BUILD_DIR}"
    echo "Emulator running:  $("${SFDK}" emulator status 2>/dev/null | sed -n 's/^running:[[:space:]]*//p' | head -n 1 || echo unknown)"
    echo "SFDK config:"
    "${SFDK}" config --show 2>/dev/null | sed 's/^/  /'

    local running
    running="$("${SFDK}" emulator status 2>/dev/null | sed -n 's/^running:[[:space:]]*//p' | head -n 1 || true)"
    if [[ "${running}" == "yes" ]]; then
        echo ""
        echo "Emulator diagnostics:"
        ssh_exec root sh -s <<'REMOTE_STATUS'
echo "  Installed app RPMs:"
rpm -q harbour-music-assistant harbour-music-assistant-debuginfo harbour-music-assistant-debugsource 2>&1 | sed 's/^/    /' || true
echo "  Crash tools:"
rpm -q sp-rich-core sp-rich-core-postproc gdb gdb-qml-stacktrace gdb-gdbserver 2>&1 | sed 's/^/    /' || true
echo "  core_pattern:    $(cat /proc/sys/kernel/core_pattern)"
echo "  suid_dumpable:   $(cat /proc/sys/fs/suid_dumpable)"
echo "  journal usage:   $(journalctl --disk-usage 2>&1)"
echo "  core-dumps dir:  $(ls -1 /var/cache/core-dumps 2>/dev/null | wc -l) file(s)"
echo "  running app PID: $(pgrep -f '^/usr/bin/harbour-music-assistant' | tr '\n' ' ' || echo none)"
REMOTE_STATUS
    fi
}

main() {
    local cmd="${1:-}"
    shift || true

    case "${cmd}" in
        setup)
            cmd_setup "$@"
            ;;
        build)
            cmd_build "$@"
            ;;
        deploy)
            cmd_deploy "$@"
            ;;
        run)
            cmd_run "$@"
            ;;
        journal)
            cmd_journal "$@"
            ;;
        gdb)
            cmd_gdb "$@"
            ;;
        crashdumps)
            cmd_crashdumps "$@"
            ;;
        status)
            cmd_status "$@"
            ;;
        -h|--help|"")
            usage
            exit 0
            ;;
        *)
            echo "Error: Unknown command '${cmd}'" >&2
            usage >&2
            exit 1
            ;;
    esac
}

main "$@"
