#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""IS-05 master_enable of the senders and the flows on the disk (SPEC §8.2), and the output
directory (SPEC §9). Starts its own containers on /dev/shm, without a registry: 1080p50 fill_key
(three senders) with 1 s of history. Standard library only.

    sender_test.py <image> [container prefix] [first port]
"""
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

IMAGE = sys.argv[1]
PREFIX = sys.argv[2] if len(sys.argv) > 2 else "mbs-it"
WEB = int(sys.argv[3]) if len(sys.argv) > 3 else 8210
NMOS = WEB + 1
NAME = f"{PREFIX}-sender"
ROOT = tempfile.mkdtemp(prefix=f"{PREFIX}-sender-", dir="/dev/shm")
DOMAIN = f"{ROOT}/out"
INSIDE = "/Volumes/mxl/out"  # the same directory in the container
FOREIGN = "11111111-2222-4333-8444-555555555555"


def docker(*args, check=True):
    return subprocess.run(["docker", *args], capture_output=True, text=True, check=check)


def start(name, **settings):
    env = {"BROWSER_RENDER": "software", "WEB_PORT": WEB, "NMOS_PORT": NMOS, "NMOS_HOST_ADDRESS": "192.0.2.1", "NMOS_SEED": "sender",
           "BROWSER_DEVTOOLS_PORT": WEB + 5, "LOG_FORMAT": "text", "BROWSER_KEY_MODE": "fill_key", "MXL_HISTORY_DURATION_NS": "1000000000",
           "MXL_CLEANUP_ON_EXIT": "true", "MXL_OUTPUT_DOMAIN_DIR": INSIDE, **settings}
    options = [part for key, value in env.items() for part in ("-e", f"{key}={value}")]
    docker("run", "-d", "--name", name, "--network", "host", "--shm-size", "1g", "-v", f"{ROOT}:/Volumes/mxl", *options, IMAGE)


def logs(name=NAME):
    result = docker("logs", name)
    return result.stdout + result.stderr


def request(method, url, body=None):
    """Status and JSON body, also of an error."""
    data = None if body is None else json.dumps(body).encode()
    call = urllib.request.Request(url, method=method, data=data, headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(call, timeout=10) as response:
            return response.status, json.loads(response.read() or b"null")
    except urllib.error.HTTPError as error:
        return error.code, json.loads(error.read() or b"null")


def web(path, method="GET", body=None):
    return request(method, f"http://127.0.0.1:{WEB}{path}", body)


def is05(path, method="GET", body=None):
    return request(method, f"http://127.0.0.1:{NMOS}/x-nmos/connection/v1.2/{path}", body)


def patch(sender, **body):
    return is05(f"single/senders/{sender['id']}/staged", "PATCH", body)


def switch(sender, on, **more):
    status, staged = patch(sender, master_enable=on, activation={"mode": "activate_immediate"}, **more)
    assert status == 200, (status, staged)


def wait(what, condition, seconds=10.0):
    began = time.time()
    while not condition():
        assert time.time() - began < seconds, f"{what}: not within {seconds} s"
        time.sleep(0.02)
    return time.time() - began


def alive():
    try:
        return web("/readyz")[0] == 200
    except OSError:
        return False


def flow(sender):
    return f"{DOMAIN}/{sender['flow_id']}.mxl-flow"


def senders():
    return web("/api/v1/nmos")[1]["senders"]


def agree(name, sender, on):
    """IS-05, IS-04, the status, the metric and the disk say the same; the function stays ready."""
    wait(f"{name} {on} on the disk", lambda: os.path.exists(flow(sender)) is on, 1.0)
    active = is05(f"single/senders/{sender['id']}/active")[1]
    assert active["master_enable"] is on, active
    assert active["transport_params"] == [{"mxl_domain_id": web("/api/v1/nmos")[1]["domain_id"], "mxl_flow_id": sender["flow_id"]}], active
    node = request("GET", f"http://127.0.0.1:{NMOS}/x-nmos/node/v1.3/senders/{sender['id']}")[1]
    assert node["subscription"]["active"] is on and node["flow_id"] == sender["flow_id"], node
    assert senders()[name]["enabled"] is on
    with urllib.request.urlopen(f"http://127.0.0.1:{WEB}/metrics", timeout=5) as response:
        assert f'mxl_browser_source_sender_enabled{{sender="{name}"}} {int(on)}' in response.read().decode()
    assert web("/readyz")[0] == 200, web("/readyz")
    assert web("/livez")[0] == 200


def reader(sender, seconds):
    return subprocess.Popen(["docker", "exec", NAME, "mxl-bs-grain-reader", "counter", "--domain", INSIDE, "--flow", sender["flow_id"],
                             "--width", "1920", "--seconds", str(seconds)], stdout=subprocess.PIPE, text=True)


def result(process):
    found = re.search(r"RESULT grains=(\d+) .*unreadable=(\d+)", process.communicate()[0])
    assert found
    return int(found[1]), int(found[2])


def restart(*how):
    docker(*how, NAME)
    if how[0] == "kill":
        docker("start", NAME)
    wait("ready after a restart", alive, 60)


def test_each(all_senders):
    for name, sender in all_senders.items():
        others = {n: os.stat(f"{flow(s)}/data").st_ino for n, s in all_senders.items() if n != name}
        for on in (False, False, True, True):  # twice the same changes nothing
            switch(sender, on)
            agree(name, sender, on)
        assert others == {n: os.stat(f"{flow(s)}/data").st_ino for n, s in all_senders.items() if n != name}, "another flow was replaced"
        assert result(reader(sender, 1))[0] > 20 if name != "audio" else True
    text = logs()
    for name in all_senders:
        for event in ("sender_enabled", "sender_disabled"):
            lines = [line for line in text.splitlines() if event in line and name in line]
            assert len(lines) == 1 and "127.0.0.1" in lines[0], (event, name, lines)
    assert "mxl_flows_removed" not in text and "mxl_flows_recreated" not in text
    print("senders: each one off and on: IS-05, IS-04, status, metric and disk agree, the other flows stay")


def test_readers_and_others(video, key):
    """Two readers hold the video flow; a reader of the key flow sees every grain while the video goes off and on."""
    held = [reader(video, 8), reader(video, 8)]
    other = reader(key, 8)
    time.sleep(1)
    times = []
    for _ in range(4):
        switch(video, False)
        wait("video off the disk with two readers", lambda: not os.path.exists(flow(video)), 1.0)
        time.sleep(0.3)
        switch(video, True)
        times.append(wait("video on the disk", lambda: os.path.exists(f"{flow(video)}/data"), 1.0))
        time.sleep(0.3)
    for process in held:
        result(process)
    grains, unreadable = result(other)
    assert unreadable == 0 and grains > 350, (grains, unreadable)
    print(f"senders: video off with two readers, back after {max(times) * 1000:.0f} ms at most; the key flow: {grains} grains, none lost")


def test_null_and_refused(video, audio):
    switch(video, False, transport_params=[{"mxl_domain_id": None, "mxl_flow_id": None}])
    agree("video", video, False)
    switch(video, True, transport_params=[{"mxl_domain_id": "auto", "mxl_flow_id": None}])
    agree("video", video, True)

    before = [is05(f"single/senders/{s['id']}/{part}")[1] for s in (video, audio) for part in ("staged", "active")]
    for params in ({"mxl_flow_id": FOREIGN}, {"mxl_domain_id": FOREIGN}, {"mxl_flow_id": audio["flow_id"]}):
        for activation in ({}, {"activation": {"mode": "activate_immediate"}},
                           {"activation": {"mode": "activate_scheduled_relative", "requested_time": "1:0"}}):
            body = {"master_enable": False, "transport_params": [params], **activation}
            assert patch(video, **body)[0] == 400, body
            status, answers = is05("bulk/senders", "POST", [{"id": video["id"], "params": body}])
            assert status == 200 and answers[0]["code"] == 400, answers
    assert before == [is05(f"single/senders/{s['id']}/{part}")[1] for s in (video, audio) for part in ("staged", "active")]
    agree("video", video, True)

    # Only staged: nothing happens. Then scheduled: it happens at its time.
    assert patch(video, master_enable=False)[0] == 200
    time.sleep(0.5)
    agree("video", video, True)
    assert patch(video, activation={"mode": "activate_scheduled_relative", "requested_time": "1:0"})[0] == 202
    assert os.path.exists(flow(video))
    wait("scheduled off", lambda: not os.path.exists(flow(video)), 3)
    agree("video", video, False)
    status, answers = is05("bulk/senders", "POST", [{"id": s["id"], "params": {"master_enable": on, "activation": {"mode": "activate_immediate"}}}
                                                      for s, on in ((video, True), (audio, False))])
    assert status == 200 and all(a["code"] == 200 for a in answers), answers
    agree("video", video, True)
    agree("audio", audio, False)
    switch(audio, True)
    agree("audio", audio, True)
    print("senders: null means the own ids, foreign ids are refused with 400 and change nothing; staged, scheduled and bulk")


def test_restarts(video):
    switch(video, False)
    agree("video", video, False)
    restart("restart", "-t", "20")
    agree("video", senders()["video"], False)

    # An import does not switch a sender.
    document = web("/api/v1/config/export")[1]
    document["senders"] = {"video": True, "audio": False}
    assert web("/api/v1/config/import", "POST", document)[0] == 200
    agree("video", video, False)
    agree("audio", senders()["audio"], True)

    # The flow of a killed process is on the disk, the sender is off: the start removes it.
    switch(video, True)
    agree("video", video, True)
    docker("exec", NAME, "cp", "-a", f"{INSIDE}/{video['flow_id']}.mxl-flow", "/Volumes/mxl/left")
    switch(video, False)
    agree("video", video, False)
    docker("exec", NAME, "mv", "/Volumes/mxl/left", f"{INSIDE}/{video['flow_id']}.mxl-flow")
    restart("kill")
    agree("video", senders()["video"], False)

    # Another format while the sender is off: on again, it writes the new flow.
    assert web("/api/v1/config", "PUT", {"BROWSER_FORMAT": "720p50"})[0] == 200
    restart("restart", "-t", "20")
    new = senders()["video"]
    assert new["id"] == video["id"] and new["flow_id"] != video["flow_id"]
    agree("video", new, False)
    switch(new, True)
    agree("video", new, True)
    assert not os.path.exists(flow(video))
    print("senders: off survives a restart, a kill and a new format; an import does not switch a sender")


def test_directory():
    """A directory of another domain: exit 78, nothing written. The same id in capital letters is fine."""
    os.mkdir(DOMAIN)
    os.chmod(DOMAIN, 0o777)
    with open(f"{DOMAIN}/domain_def.json", "w", encoding="utf-8") as file:
        json.dump({"id": "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee", "label": "x", "description": "", "tags": {}}, file)
    start(f"{NAME}-b", MXL_OUTPUT_DOMAIN_ID=FOREIGN)
    assert docker("wait", f"{NAME}-b").stdout.strip() == "78", logs(f"{NAME}-b")
    assert "MXL_OUTPUT_DOMAIN_ID" in logs(f"{NAME}-b")
    assert os.listdir(DOMAIN) == ["domain_def.json"], os.listdir(DOMAIN)
    start(f"{NAME}-c", MXL_OUTPUT_DOMAIN_ID="AAAAAAAA-BBBB-4CCC-8DDD-EEEEEEEEEEEE")
    wait("ready with the id in capital letters", alive, 60)
    docker("stop", "-t", "20", f"{NAME}-c")
    assert not os.path.exists(DOMAIN), logs(f"{NAME}-c")
    print("directory: another domain id ends the start with 78, nothing written; capital letters are the same id")


def main():
    os.chmod(ROOT, 0o777)
    start(NAME)
    wait("ready", alive, 60)
    all_senders = senders()
    assert set(all_senders) == {"video", "key", "audio"}
    test_each(all_senders)
    test_readers_and_others(all_senders["video"], all_senders["key"])
    test_null_and_refused(all_senders["video"], all_senders["audio"])
    test_restarts(all_senders["video"])
    docker("stop", "-t", "20", NAME)
    assert not os.path.exists(DOMAIN), logs()
    test_directory()
    os.rmdir(ROOT)
    print("OK")


if __name__ == "__main__":
    main()
