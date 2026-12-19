"""PORT-P4-05: the companion-chip WiFi backend, its dependencies and what it must never do.

Reads the git index (LEG-38), never a build output, and strips comments so a sentence in a
comment is not a violation.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

BACKEND = "arch/xtensa_esp32s3/hal/hal_wifi_hosted.c"
COMPONENT = "platform/esp_idf/duneos_hosted"
KERNEL_MANIFEST = "kernel/duneos_kernel/idf_component.yml"
GUITION = "guition-jc4880p443c"

_COMMENTS = re.compile(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', re.S)


def git(*args):
    proc = subprocess.run(["git", "-C", str(REPO_ROOT), *args],
                          capture_output=True, check=True)
    return proc.stdout.decode(errors="replace")


def blob(path):
    sha = git("ls-files", "-s", "--", path).split()[1]
    return git("cat-file", "blob", sha)


def strip_comments(text):
    def keep(m):
        s = m.group(0)
        return s if s.startswith('"') else "\n" * s.count("\n")
    return _COMMENTS.sub(keep, text)


def strip_hash_comments(text):
    return "\n".join(ln.split("#", 1)[0] for ln in text.splitlines())


def hosted_manifests():
    found = []
    for path in git("ls-files", "--", "*idf_component.yml").split():
        if re.search(r"espressif/esp_hosted\b", blob(path)):
            found.append(path)
    return found


# --- dependencies (AC5) -------------------------------------------------


def test_esp_hosted_is_declared_in_exactly_one_manifest_and_not_the_kernels():
    assert hosted_manifests() == [COMPONENT + "/idf_component.yml"]
    assert "esp_hosted" not in blob(KERNEL_MANIFEST)
    assert "esp_wifi_remote" not in blob(KERNEL_MANIFEST)


def test_every_hosted_dependency_is_pinned_exactly():
    text = blob(COMPONENT + "/idf_component.yml")
    deps = re.findall(r"^\s{2}(espressif/[\w.-]+):\s*\n\s+version:\s*\"([^\"]+)\"", text, re.M)
    names = {name for name, _ in deps}
    assert {"espressif/esp_hosted", "espressif/esp_wifi_remote"} <= names
    for name, version in deps:
        assert re.fullmatch(r"==\d+\.\d+\.\d+", version), (name, version)


def test_only_a_hosted_board_sees_the_component():
    setup = blob("platform/esp_idf/setup.cmake")
    assert "CONFIG_DUNEOS_WIFI_TRANSPORT_ESP_HOSTED_SDIO=y" in setup
    assert re.search(r"if\(NOT DUNEOS_WIFI_HOSTED\)\s*list\(APPEND EXCLUDE_COMPONENTS duneos_hosted\)",
                     setup)
    kernel = blob("kernel/duneos_kernel/CMakeLists.txt")
    assert re.search(r"if\(_duneos_hosted_line\)\s*list\(APPEND DUNEOS_KERNEL_REQUIRES duneos_hosted\)",
                     kernel)


def test_the_hosted_constructor_is_taken_out_of_the_component():
    cmake = blob(COMPONENT + "/CMakeLists.txt")
    assert "port_esp_hosted_host_init" in cmake
    assert "COMPONENT_LIB" in cmake


def test_the_lock_rewrite_note_names_the_guition():
    for path in ("CONTRIBUTING.md", "docs/dev/contributing.md"):
        assert GUITION in blob(path), path


# --- the backend is compiled by the RISC-V arch only (AC7, AC10e) --------


def test_only_the_riscv_arch_compiles_the_hosted_backend_under_its_symbol():
    riscv = blob("arch/riscv32/arch.cmake")
    assert re.search(r"if\(CONFIG_DUNEOS_WIFI_TRANSPORT_ESP_HOSTED_SDIO\)\s*(?:#[^\n]*\s*)*"
                     r"list\(APPEND DUNEOS_KERNEL_SRCS \"[^\"]*/hal_wifi_hosted\.c\"\)", riscv)
    for path in git("ls-files", "--", "arch/", "kernel/", "platform/").split():
        if path.endswith(("CMakeLists.txt", ".cmake")) and path not in ("arch/riscv32/arch.cmake", "kernel/duneos_kernel/CMakeLists.txt"):
            assert "hal_wifi_hosted" not in strip_hash_comments(blob(path)), path


# --- what the backend must never do (AC9) --------------------------------


def backend_code():
    return strip_comments(blob(BACKEND))


def test_no_credential_reaches_a_log_or_print_call():
    code = backend_code()
    sinks = r"\b(?:klog_[a-z]|klog_write|ESP_LOG[A-Z]|ESP_DRAM_LOG[A-Z]|esp_rom_printf|printf|" \
            r"fprintf|dprintf|snprintf|puts|perror)\w*\s*\("
    secret = re.compile(r"\b(?:psk|password|passwd|passphrase|pwd|secret|pass|wc\.sta|wc\.ap)\b")
    for call in re.finditer(sinks, code):
        depth, i = 0, call.end() - 1
        while i < len(code):
            depth += code[i] == "("
            depth -= code[i] == ")"
            if depth == 0:
                break
            i += 1
        args = code[call.start():i + 1]
        assert not secret.search(args), args


def test_the_credential_check_catches_a_leak():
    leaky = 'klog_i(TAG, "joining with %s", psk);'
    sinks = re.search(r"\bklog_[a-z]\w*\s*\(", leaky)
    assert sinks and re.search(r"\bpsk\b", leaky)


def test_the_credential_copies_are_wiped_after_use():
    code = backend_code()
    assert len(re.findall(r"memset\(&wc, 0, sizeof\(wc\)\);\s*if \(err != ESP_OK\)", code)) == 1
    assert re.search(r"int hal_wifi_start_ap\([^)]*\)\s*\{[^}]*-ENOTSUP", code)


def test_no_wait_is_unbounded():
    code = backend_code()
    for forbidden in ("portMAX_DELAY", "OSAL_WAIT_FOREVER", "UINT32_MAX", "HOSTED_BLOCK_MAX",
                      "while (1)", "for (;;)"):
        assert forbidden not in code, forbidden
    for call in re.finditer(r"osal_sem_take\(([^;]*)\)", code):
        assert re.search(r"\b(?:TRANSPORT_UP_TIMEOUT_MS|0)\b", call.group(1)), call.group(0)


def test_the_retry_policy_has_a_finite_bound():
    code = backend_code()
    attempts = int(re.search(r"#define SCAN_ATTEMPTS\s+(\d+)", blob(BACKEND)).group(1))
    assert 1 < attempts <= 5
    assert re.search(r"for \(int attempt = 0; attempt < SCAN_ATTEMPTS; attempt\+\+\)", code)
    timeout = int(re.search(r"#define TRANSPORT_UP_TIMEOUT_MS\s+(\d+)", blob(BACKEND)).group(1))
    assert 0 < timeout <= 30000


def test_the_transport_cannot_restart_the_board_on_a_failure():
    bspgen = blob("tools/duneos-bspgen.py")
    assert "# CONFIG_ESP_HOSTED_TRANSPORT_RESTART_ON_FAILURE is not set" in bspgen
    assert "CONFIG_ESP_HOSTED_HOST_RESTART_NO_COMMUNICATION_WITH_SLAVE" not in bspgen


def test_the_backend_registers_nothing_with_the_esp_vfs_and_names_no_lwip():
    code = backend_code()
    assert not re.search(r"#\s*include\s*[<\"](?:esp_vfs|lwip/|esp_netif)", code)
    assert "esp_vfs_register" not in code
    assert "esp_netif" not in code


def test_the_raw_frame_calls_say_not_supported_on_the_companion():
    code = backend_code()
    assert re.search(r"int hal_wifi_raw_ready\(void\)\s*\{\s*return -ENOTSUP;", code)
    assert re.search(r"int hal_wifi_raw_tx\([^)]*\)\s*\{[^}]*return -ENOTSUP;", code)


def test_the_usb_manifest_options_esp_hosted_rules_on_are_defined_here():
    kconfig = blob("kernel/duneos_kernel/Kconfig")
    for name in ("CDC_ACM", "CHERRYUSB", "RNDIS"):
        assert re.search(rf"config ESP_HOSTED_HOST_USB_{name}_MANIFEST\n\s+int \"[^\"]+\"\n\s+default 0", kconfig)
