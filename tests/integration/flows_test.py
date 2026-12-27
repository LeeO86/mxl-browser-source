#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Output flows removed from outside (SPEC §9) against a running container: the video flow, the
audio flow and then the whole domain directory are moved away; each time a new reader must get new
grains under the same flow id again. Standard library only.

    flows_test.py [host:port] [container] [domain-dir] [nmos-port]
"""
import json
import os
import time

from nmos_test import DOMAIN, grains_read, wait_ready
from ops_test import call, docker, metric


def file_id(path):
    return docker("stat", "-c", "%i", path).strip()


def move_away(path, watched, name):
    """Moves `path` away and waits until `watched` (a flow's data file) is there again."""
    before = file_id(watched)
    assert before, f"{watched} is missing before the test"
    docker("mv", path, f"{os.path.dirname(DOMAIN)}/gone-{name}")
    end = time.time() + 10
    while time.time() < end:
        if file_id(watched) not in ("", before):
            return
        time.sleep(0.2)
    raise AssertionError(f"{name}: {watched} was not created again within 10 s")


def main():
    senders = call("GET", "/api/v1/nmos")[1]["senders"]
    video, audio = (f"{DOMAIN}/{senders[s]['flow_id']}.mxl-flow" for s in ("video", "audio"))
    domain_id = json.loads(docker("cat", f"{DOMAIN}/domain_def.json"))["id"]
    count = metric("mxl_flows_recreated_total")

    move_away(video, f"{video}/data", "video")
    wait_ready()
    assert grains_read(senders["video"]["flow_id"]) > 50
    assert metric("mxl_flows_recreated_total") == count + 1

    kept = file_id(f"{video}/data")
    move_away(audio, f"{audio}/data", "audio")
    wait_ready()
    assert file_id(f"{video}/data") == kept, "the video flow was replaced with the audio flow"
    assert metric("mxl_flows_recreated_total") == count + 2

    move_away(DOMAIN, f"{video}/data", "domain")
    wait_ready()
    assert json.loads(docker("cat", f"{DOMAIN}/domain_def.json"))["id"] == domain_id
    assert file_id(f"{audio}/data"), "no audio flow in the new domain directory"
    assert grains_read(senders["video"]["flow_id"]) > 50
    assert metric("mxl_flows_recreated_total") == count + 4
    print("flows: video flow, audio flow and domain directory created again after they were removed")


if __name__ == "__main__":
    main()
