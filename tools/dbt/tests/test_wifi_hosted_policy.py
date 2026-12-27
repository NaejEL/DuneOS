"""The WiFi companion: DuneOS speaks to it itself, and what its host must never do.

Reads the git index (LEG-38), never a build output, and strips comments so a sentence in a
comment is not a violation.
"""

import re
import subprocess
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

HOSTED = "kernel/duneos_kernel/src/drivers/net/hosted/"
BACKEND = HOSTED + "hal_wifi_hosted.c"
UPDATE = HOSTED + "hal_companion_hosted.c"
TRANSPORT = "arch/xtensa_esp32s3/hal/hosted_sdio.c"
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


def sources():
    return [p for p in git("ls-files", "--", HOSTED).split() if p.endswith((".c", ".h"))] + [TRANSPORT]


def test_no_manifest_names_espressifs_host():
    for path in git("ls-files", "--", "*idf_component.yml").split():
        assert not re.search(r"espressif/(?:esp_hosted|esp_wifi_remote)\b", blob(path)), path


def test_the_lock_rewrite_note_names_the_guition():
    for path in ("CONTRIBUTING.md", "docs/dev/contributing.md"):
        assert GUITION in blob(path), path


def test_only_the_transport_names_the_sdk():
    sdk = re.compile(r"#\s*include\s*[<\"](?:esp_|sdmmc|driver/|freertos/|lwip/)|\besp_(?:wifi|hosted|netif|event)_\w+\s*\(")
    named = [p for p in sources() if sdk.search(strip_comments(blob(p)))]
    assert named == [TRANSPORT]
    assert "esp_hosted" not in strip_comments(blob(TRANSPORT)).replace("hosted_sdio", "")


def test_the_requests_that_write_firmware_are_named_in_one_place():
    writes = re.compile(r"\bHOSTED_UPDATE_(?:BEGIN|WRITE|END|SWITCH)\b")
    named = {p for p in git("ls-files", "--", "kernel/", "arch/", "platform/").split()
             if p.endswith((".c", ".h")) and writes.search(strip_comments(blob(p)))}
    # the backend; the link that refuses them; their numbers, and which have no body
    assert named == {UPDATE, HOSTED + "hosted.c", HOSTED + "hosted_rpc.h", HOSTED + "hosted_rpc.c"}
    core = strip_comments(blob(HOSTED + "hosted.c"))
    assert re.search(r"if \(writes_firmware\(rq->call\) && !s\.updating\) return -EPERM;", core)
    begins = [p for p in sources() if re.search(r"\bhosted_update\(true\)", strip_comments(blob(p)))]
    assert begins == [UPDATE]


def sinks_with(code, secret):
    sinks = r"\b(?:klog_[a-z]|klog_write|ESP_LOG[A-Z]|ESP_DRAM_LOG[A-Z]|esp_rom_printf|printf|" \
            r"fprintf|dprintf|snprintf|puts|perror)\w*\s*\("
    found = []
    for call in re.finditer(sinks, code):
        depth, i = 0, call.end() - 1
        while i < len(code):
            depth += code[i] == "("
            depth -= code[i] == ")"
            if depth == 0:
                break
            i += 1
        if re.search(secret, code[call.start():i + 1]):
            found.append(code[call.start():i + 1])
    return found


SECRET = r"\b(?:psk|password|passwd|passphrase|pwd|secret|key|control_tx|control_frame)\b"


def test_no_credential_reaches_a_log_or_print_call():
    for path in sources():
        assert sinks_with(strip_comments(blob(path)), SECRET) == [], path
    assert sinks_with('klog_i(TAG, "joining with %s", psk);', SECRET)


def test_the_buffers_that_held_a_key_are_wiped():
    code = strip_comments(blob(HOSTED + "hosted.c"))
    assert "memset(s.control_tx, 0, CONTROL_TX_MAX);" in code
    assert "memset(s.control_frame, 0, HOSTED_HEAD + n);" in code


def test_no_wait_is_unbounded_but_a_tasks_own():
    for path in sources():
        code = strip_comments(blob(path))
        for forbidden in ("portMAX_DELAY", "UINT32_MAX", "while (1)"):
            assert forbidden not in code, (path, forbidden)
        # hosted.c: a link that is down. The transport: its interrupt task, not armed, and armed.
        allowed = {HOSTED + "hosted.c": 1, TRANSPORT: 2}.get(path, 0)
        assert len(re.findall(r"OSAL_WAIT_FOREVER", code)) == allowed, path


def test_the_raw_frame_calls_say_not_supported_on_the_companion():
    code = strip_comments(blob(BACKEND))
    assert re.search(r"int hal_wifi_raw_ready\(void\)\s*\{\s*return -ENOTSUP;", code)
    assert re.search(r"int hal_wifi_raw_tx\([^)]*\)\s*\{[^}]*return -ENOTSUP;", code)
