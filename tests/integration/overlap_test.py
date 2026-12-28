#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Two instances with the same settings on one domain (SPEC §9), as when an old and a new one
overlap: a flow removed from outside comes back once and stays, and neither an instance that stops
nor one that cannot start removes the output of the running one. Starts its own containers on
/dev/shm, without a registry. Standard library only.

    overlap_test.py <image> [container prefix] [first port]
"""
import json
import os
import subprocess
import sys
import tempfile
import time
import urllib.request

IMAGE = sys.argv[1]
PREFIX = sys.argv[2] if len(sys.argv) > 2 else "mbs-it"
PORT = int(sys.argv[3]) if len(sys.argv) > 3 else 8180
ROOT = tempfile.mkdtemp(prefix=f"{PREFIX}-overlap-", dir="/dev/shm")
DOMAIN = f"{ROOT}/overlap"


def docker(*args):
    return subprocess.run(["docker", *args], capture_output=True, text=True, check=True)


def start(name, web, nmos):
    docker("run", "-d", "--name", f"{PREFIX}-{name}", "--network", "host", "--shm-size", "1g", "-v", f"{ROOT}:/Volumes/mxl",
           "-e", "BROWSER_RENDER=software", "-e", f"WEB_PORT={web}", "-e", f"NMOS_PORT={nmos}", "-e", "NMOS_HOST_ADDRESS=127.0.0.1",
           "-e", "NMOS_DNS_SD=false", "-e", "NMOS_SEED=overlap", "-e", f"BROWSER_DEVTOOLS_PORT={web + 5}", "-e", "LOG_FORMAT=text",
           "-e", "MXL_CLEANUP_ON_EXIT=true", "-e", "MXL_OUTPUT_DOMAIN_DIR=/Volumes/mxl/overlap", IMAGE)


def wait_live(web):
    end = time.time() + 60
    while time.time() < end:
        try:
            return urllib.request.urlopen(f"http://127.0.0.1:{web}/readyz", timeout=2).status
        except OSError:
            time.sleep(0.5)
    raise AssertionError(f"port {web} not ready")


def files():
    """Every file of the domain that must stay, with its inode."""
    paths = [f"{DOMAIN}/domain_def.json"] + [f"{DOMAIN}/{d}/data" for d in os.listdir(DOMAIN) if d.endswith(".mxl-flow")]
    return {p: os.stat(p).st_ino for p in paths}


def logs(name):
    result = docker("logs", f"{PREFIX}-{name}")
    return result.stdout + result.stderr


def main():
    os.chmod(ROOT, 0o777)
    start("a", PORT, PORT + 1)
    wait_live(PORT)
    before = files()
    assert len(before) == 3, before
    start("b", PORT + 10, PORT + 11)
    wait_live(PORT + 10)
    assert files() == before, "the second instance replaced a flow of the first"

    senders = json.load(urllib.request.urlopen(f"http://127.0.0.1:{PORT}/api/v1/nmos", timeout=5))["senders"]
    video = f"{DOMAIN}/{senders['video']['flow_id']}.mxl-flow"
    docker("exec", f"{PREFIX}-a", "mv", f"/Volumes/mxl/overlap/{os.path.basename(video)}", "/Volumes/mxl/overlap/gone")
    time.sleep(4)
    before = files()
    assert len(before) == 3, before
    for _ in range(50):
        assert files() == before, "the instances replace each other's flow"
        time.sleep(0.1)
    for name in ("a", "b"):
        assert logs(name).count("mxl_flows_recreated") == 1, logs(name)

    docker("stop", "-t", "20", f"{PREFIX}-b")
    assert "domain_cleanup_skipped" in logs("b"), logs("b")
    assert files() == before, "the instance that stopped removed the output of the other"

    start("c", PORT, PORT + 21)  # the web port of the first one: exit 75
    assert docker("wait", f"{PREFIX}-c").stdout.strip() == "75", logs("c")
    time.sleep(2)
    assert files() == before, "an instance that could not start removed the output of the other"
    assert logs("a").count("mxl_flows_removed") == 1, logs("a")

    docker("stop", "-t", "20", f"{PREFIX}-a")
    assert not os.path.exists(DOMAIN), "the last instance did not remove the domain"
    os.rmdir(ROOT)
    print("overlap: a removed flow comes back once, a second instance that stops or cannot start leaves the output")


if __name__ == "__main__":
    main()
