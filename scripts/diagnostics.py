"""Bounded, allowlisted receiver for the application's diagnostic protocol."""
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import socket
import time
import uuid

EVENTS = {
    "steam.stage": ("INFO", False), "steam.result": ("INFO", False), "steam.failed": ("ERROR", False),
    **{f"perf.{name}": ("INFO", False) for name in ["poll","frame","input","samples","poll_count","memory","graphics","covers","decoder","decode_count","released","probe_size","probe_build","probe_query","probe_page","probe_sort","probe_done"]},
    "perf.probe_failed": ("WARN", False),
    **{f"metadata.{name}": ("INFO", False) for name in ["loaded","saved","cleared","miss"]},
    "metadata.failed": ("WARN", False),
    "library.failed": ("WARN", False), "library.retry": ("INFO", False),
    "search.applied": ("INFO", False),
    "sort.applied": ("INFO", False),
    "cover.result": ("INFO", False),
    "navigation.focus": ("INFO", False),
    "playtime.complete": ("INFO", False), "playtime.zero": ("INFO", False), "playtime.state": ("INFO", False),
    "catalog.page": ("INFO", False), "catalog.complete": ("INFO", False), "licenses.page": ("INFO", False), "licenses.complete": ("INFO", False),
    "auth.state": ("INFO", False), "auth.qr_ready": ("INFO", False),
    "pairing.state": ("INFO", False), "pairing.storage_failed": ("ERROR", False),
    **{f"contract.{name}": ("INFO", False) for name in ["library", "playtime", "identity"]},
    **{f"storage.{name}": ("INFO", False) for name in
       ["default", "loaded", "saved", "interrupted", "generation", "space", "modes", "owner",
        "imports", "module", "module_list", "resolve", "initialize", "query", "file_metadata", "file_links"]},
    "storage.recovered": ("WARN", False), "storage.failed": ("WARN", False),
    "network.initialized": ("INFO", False), "network.init_failed": ("ERROR", False),
    **{f"network.{name}": ("INFO", False) for name in ["phase", "ready", "cert_rejected", "cancelled"]},
    "network.timeout": ("WARN", False), "network.failed": ("WARN", False),
    **{f"network.{name}": ("INFO", False) for name in
       ["tls_seed_start", "tls_seed_ready", "tls_ca_ready", "tls_handshake_start", "tls_handshake_ready"]},
    "app.start": ("INFO", False), "logging.udp_unavailable": ("WARN", False),
    "notification.ok": ("INFO", False), "notification.failed": ("ERROR", False),
    "selftest.warning": ("WARN", True), "selftest.error": ("ERROR", True),
    "app.exit": ("INFO", False),
    "video.ready": ("INFO", False), "video.frame": ("INFO", False),
    "video.complete": ("INFO", False), "video.closed": ("INFO", False),
    "install.created": ("INFO", False), "install.file": ("INFO", False),
    "install.ready": ("INFO", False), "install.failed": ("ERROR", False),
    "install.mode": ("INFO", False), "install.permissions_ready": ("INFO", False),
    "install.update_ready": ("INFO", False), "install.rollback_failed": ("ERROR", False),
    "install.prune_failed": ("WARN", False),
    "depot.stage": ("INFO", False),
    "depot.failed": ("WARN", False),
    "download.state": ("INFO", False),
    "download.progress": ("INFO", False),
    "install.stage": ("INFO", False),
    "install.error": ("WARN", False),
    "storage.target": ("INFO", False),
    "runtime.stage": ("INFO", False),
    "runtime.failed": ("WARN", False),
    "cloud.stage": ("INFO", False),
    "cloud.failed": ("WARN", False),
    "gpu.stage": ("INFO", False),
    "gpu.failed": ("WARN", False),
    "ui.renderer": ("INFO", False),
    "input.raw": ("INFO", False),
    "profile.stage": ("INFO", False),
    "steamstub.stage": ("INFO", False),
    "epic.state": ("INFO", False), "epic.auth": ("INFO", False), "epic.library": ("INFO", False),
    "rebrand.stage": ("INFO", False),
    "game.data": ("INFO", False),
    "local.scan": ("INFO", False),   # local games (docs/LOCAL_GAMES.md section 6): codes 1-13, counts or errno
    "gog.state": ("INFO", False), "gog.auth": ("INFO", False), "gog.library": ("INFO", False), "gog.lan": ("INFO", False),
    "catalog.breakdown": ("INFO", False),
    "ui.lightbar": ("INFO", False),   # DualSense light bar (docs/LIGHT_BAR.md): codes 1-5, a reason 0-3, a count or a negative SCE result
    "ui.sound": ("INFO", False),   # interface sounds (docs/UI_SOUNDS.md): codes 1-5, 0 or a negative SCE result   # Steam game count (docs/research/STEAM_GAME_COUNT.md sections 6-7): field code + count
    "input.init_failed": ("ERROR", False), "input.read_failed": ("WARN", False),
    **{f"input.{name}": ("INFO", False) for name in
       ["connected", "disconnected", "ready", "move", "repeat", "accept", "back", "exit"]},
    **{f"video.{name}_failed": ("ERROR", False) for name in
       ["open", "memory", "queue", "register", "flip", "clock", "font"]},
}
E_G_EVENTS = {"depot.stage", "depot.failed", "download.state", "download.progress", "install.stage", "install.error", "storage.target", "runtime.stage", "runtime.failed", "cloud.stage", "cloud.failed", "gpu.stage", "gpu.failed", "ui.renderer", "input.raw", "profile.stage", "steamstub.stage"}
# catalog.breakdown field codes: 1-6 PICS types, 10-12 package 0 only, 20-24 billing, 30-33 licenses, 40-42 oslist,
# 50 variant A games, 60-67 variant B classification (source, query, list, matched, moved, list only, games).
CATALOG_BREAKDOWN_CODES = {1, 2, 3, 4, 5, 6, 10, 11, 12, 20, 21, 22, 23, 24, 30, 31, 32, 33, 40, 41, 42, 50, *range(60, 69)}
# Managed budget ceiling (src/memory_budget.h APP_MEMORY_LIMIT_MAX); the budget in force is logged
# at start-up as ui.renderer 20 (MiB), with the free/configured flexible memory as 21/22.
MANAGED_LIMIT_MAX = 512 * 1024 * 1024
FIELDS = {"app", "schema", "build", "sdk", "run", "seq", "elapsed_ms", "level",
          "event", "result", "error", "simulated", "udp_enabled", "stdout_failures", "udp_failures"}


def decode_packet(data):
    if len(data) > 768:
        raise ValueError("oversized packet")
    value = json.loads(data)
    if not isinstance(value, dict) or set(value) != FIELDS:
        raise ValueError("unexpected fields")
    # "ps5steam": logs of builds before the rename (item 67) stay readable.
    if value["app"] not in ("ps5pcgamelauncher", "ps5steam") or type(value["schema"]) is not int or value["schema"] != 1:
        raise ValueError("unexpected application/schema")
    for key, pattern in [("build", r"[0-9a-f]{12}"), ("sdk", r"[A-Za-z0-9._-]{1,48}"),
                         ("run", r"[0-9a-f-]{1,63}")]:
        if not isinstance(value[key], str) or not re.fullmatch(pattern, value[key]):
            raise ValueError(f"invalid {key}")
    for key in ["seq", "elapsed_ms", "result", "error", "stdout_failures", "udp_failures"]:
        if type(value[key]) is not int or not -(2**63) <= value[key] < 2**63:
            raise ValueError(f"invalid {key}")
    if not 1 <= value["seq"] <= 16384 or value["elapsed_ms"] < -1:
        raise ValueError("invalid sequence/time")
    if value["stdout_failures"] < 0 or value["udp_failures"] < 0:
        raise ValueError("negative failure count")
    if type(value["simulated"]) is not bool or type(value["udp_enabled"]) is not bool:
        raise ValueError("invalid flags")
    event = value["event"]
    if not isinstance(event, str) or event not in EVENTS or EVENTS[event] != (value["level"], value["simulated"]):
        raise ValueError("invalid event/level")
    if event=="navigation.focus" and not (0<=value["result"]<64 and 0<=value["error"]<=4095):
        raise ValueError("invalid navigation focus")
    if event=="game.data" and not (value["result"] in (1,2,3,4,10,11,12,13,14,15,20,21,22,23)
                                 and 0<=value["error"]<=1000000):
        raise ValueError("invalid game data aggregate")
    if event=="library.failed" and not (1<=value["result"]<=13 and 0<=value["error"]<=599):
        raise ValueError("invalid library failure")
    if event=="library.retry" and not (value["result"] in [5,6] and 1<=value["error"]<=3):
        raise ValueError("invalid library retry")
    if event=="sort.applied" and not (1<=value["result"]<=4 and 0<=value["error"]<=20000):
        raise ValueError("invalid sort summary")
    if event=="search.applied" and not (0<=value["result"]<=20000 and 0<=value["error"]<=64):
        raise ValueError("invalid search summary")
    if event=="cover.result" and not (value["result"] in [2,3] and value["error"] in [5,6,7,8,9] and ((value["result"]==2)==(value["error"]==5))):
        raise ValueError("invalid cover result")
    if event in ['metadata.loaded','metadata.saved'] and not (0<=value['result']<=20000 and value['error']==0):
        raise ValueError('invalid metadata count')
    if event=='metadata.cleared' and (value['result'] or value['error']):
        raise ValueError('invalid metadata clear')
    if event=='metadata.miss' and not (value['result'] in [1,2] and value['error']==0):
        raise ValueError('invalid metadata miss')
    if event=='metadata.failed' and not (1<=value['result']<=3 and 1<=value['error']<=4095):
        raise ValueError('invalid metadata failure')
    if event=="steam.stage" and not (1<=value["result"]<=32 and value["error"]==0):raise ValueError("invalid Steam stage")
    if event=="steam.result" and not (0<=value["result"]<=4096 and 0<=value["error"]<=8388608):raise ValueError("invalid Steam aggregate")
    if event=="steam.failed" and not (1<=value["result"]<=32 and -2147483648<=value["error"]<=2147483647):raise ValueError("invalid Steam failure")
    # Epic (docs/EPIC_ACCOUNT.md): state 0..9 with the session store state 0..4; auth stage 1..10 (10 = ownership token
    # for a launch, docs/EPIC_LAUNCH.md) with a return code (or 101..110 with an HTTP status); library stage 1..29 with a
    # count, errno or return code.
    if event=="epic.state" and not (0<=value["result"]<=9 and 0<=value["error"]<=4):raise ValueError("invalid Epic state")
    if event=="epic.auth" and not ((1<=value["result"]<=10 and -100<=value["error"]<=2) or (101<=value["result"]<=110 and 100<=value["error"]<=599)):
        raise ValueError("invalid Epic auth stage")
    if event=="epic.library" and not (1<=value["result"]<=29 and -100<=value["error"]<=20000):raise ValueError("invalid Epic library stage")
    # GOG (docs/GOG.md): state 0..9 with the store state 0..4; auth stage 1..5 or 10 (LAN page start) with a return code or
    # errno (or 101..110 with an HTTP status); library stage 1..53 with a count, errno or return code; LAN page 1..10 counts.
    if event=="gog.state" and not (0<=value["result"]<=9 and 0<=value["error"]<=4):raise ValueError("invalid GOG state")
    if event=="gog.auth" and not ((value["result"] in (1,2,3,4,5,10) and -100<=value["error"]<=200) or (101<=value["result"]<=110 and 100<=value["error"]<=599)):
        raise ValueError("invalid GOG auth stage")
    if event=="gog.library" and not (1<=value["result"]<=53 and -100<=value["error"]<=20000):raise ValueError("invalid GOG library stage")
    if event=="gog.lan" and not (1<=value["result"]<=10 and -100<=value["error"]<=1000):raise ValueError("invalid GOG LAN event")
    if event=="ui.sound" and not (1<=value["result"]<=5 and -2147483648<=value["error"]<=0):raise ValueError("invalid UI sound event")
    # light bar: 1 write failed / 4 system status failed (negative SCE result), 2 system colour back (reason 1 game, 2 background,
    # 3 exit), 3 background (0/1), 5 colour writes of the run (count)
    if event=="ui.lightbar" and not ((value["result"] in (1,4) and -2147483648<=value["error"]<0) or (value["result"]==2 and 1<=value["error"]<=3) or
                                     (value["result"]==3 and value["error"] in (0,1)) or (value["result"]==5 and 0<=value["error"]<=1000000)):
        raise ValueError("invalid light bar event")
    if event=="catalog.breakdown" and not (value["result"] in CATALOG_BREAKDOWN_CODES and 0<=value["error"]<=20000):raise ValueError("invalid catalog breakdown")
    if event in E_G_EVENTS and not (0<=value["result"]<=1000000 and -2147483648<=value["error"]<=2147483647):
        raise ValueError("invalid section E-G stage")
    if event.startswith('perf.'):
        result,error=value['result'],value['error']
        if not (0<=result<=2147483647 and 0<=error<=2147483647):raise ValueError('invalid performance aggregate')
        if event in ['perf.memory','perf.released'] and not (result<=MANAGED_LIMIT_MAX and result<=error<=MANAGED_LIMIT_MAX):raise ValueError('invalid managed heap')
        if event=='perf.covers' and not (0<=error<=64 and result<=error*180*270*4):raise ValueError('invalid cover cache')
        if event=='perf.decoder' and result>24*1024*1024:raise ValueError('invalid decoder peak')
        if event=='perf.probe_size' and not (result in [1000,10000,20000] and error<=8*1024*1024):raise ValueError('invalid synthetic size')
        if event in ['perf.probe_build','perf.probe_done'] and result not in [1000,10000,20000]:raise ValueError('invalid probe case')
        if event=='perf.probe_failed' and result not in [1,2,1000,10000,20000]:raise ValueError('invalid probe failure')
    return value


def summarize(records):
    if not records:
        return {"outcome": "no_app_logs", "complete": False, "missing_sequences": []}
    ordered = sorted(records.values(), key=lambda item: item["seq"])
    exits = [item for item in ordered if item["event"] == "app.exit"]
    upper = exits[-1]["seq"] if exits else ordered[-1]["seq"]
    missing = sorted(set(range(1, upper + 1)) - set(records))
    start = records.get(1, {}).get("event") == "app.start"
    complete = bool(start and len(exits) == 1 and not missing and upper == ordered[-1]["seq"])
    failures = [item for item in ordered if item["level"] == "ERROR" and not item["simulated"]]
    notification_ok = any(item["event"] == "notification.ok" for item in ordered)
    application_ok = bool(complete and notification_ok and not failures and exits[-1]["result"] == 0)
    outcome = "success" if application_ok else "application_error" if complete else "partial_app_logs"
    return {"outcome": outcome, "complete": complete, "run": ordered[0]["run"],
            "build": ordered[0]["build"], "events": [item["event"] for item in ordered],
            "missing_sequences": missing, "exit_code": exits[-1]["result"] if exits else None,
            "real_errors": len(failures), "simulated_errors": sum(item["simulated"] and item["level"] == "ERROR" for item in ordered),
            "stdout_failures": max(item["stdout_failures"] for item in ordered),
            "udp_failures": max(item["udp_failures"] for item in ordered)}


class Capture:
    def __init__(self, directory, bind, port, expected_host, expected_build):
        self.expected_host = expected_host
        self.expected_build = expected_build
        self.records = {}
        self.run_id = None
        self.rejected = 0
        self.duplicates = 0
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            self.socket.bind((bind, port))
            directory = Path(directory)
            directory.mkdir(parents=True, exist_ok=True)
            stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
            self.path = directory / f"session-{stamp}-{uuid.uuid4().hex[:8]}.jsonl"
            self.output = self.path.open("x", encoding="utf-8")
        except BaseException:
            self.socket.close()
            raise
        self.host_event("capture.ready", bind=bind, port=self.socket.getsockname()[1], build=expected_build)
        print(f"Odbiornik UDP gotowy. Log: {self.path}", flush=True)

    def write(self, record):
        record["received_at"] = datetime.now(timezone.utc).isoformat()
        self.output.write(json.dumps(record, ensure_ascii=True) + "\n")
        self.output.flush()

    def host_event(self, event, **fields):
        self.write({"source": "host", "event": event, **fields})

    def collect(self, timeout):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.socket.settimeout(max(0.001, deadline - time.monotonic()))
            try:
                data, peer = self.socket.recvfrom(2048)
            except socket.timeout:
                break
            try:
                if self.expected_host and peer[0] != self.expected_host:
                    raise ValueError("unexpected peer")
                value = decode_packet(data)
                if value["build"] != self.expected_build or (self.run_id and value["run"] != self.run_id):
                    raise ValueError("unexpected build/run")
                old = self.records.get(value["seq"])
                if old is not None:
                    if old != value:
                        raise ValueError("conflicting sequence")
                    self.duplicates += 1
                    continue
                self.run_id = value["run"]
                self.records[value["seq"]] = value
                self.write({"source": "ps5", "peer": peer[0], "payload": value})
                print(f"[PS5 {value['level']}] {value['event']} seq={value['seq']} "
                      f"result={value['result']} build={value['build']} run={value['run']}", flush=True)
                if summarize(self.records)["complete"]:
                    break
            except (ValueError, UnicodeError, TypeError):
                self.rejected += 1  # Never save raw rejected packets or their potential secrets.
        summary = summarize(self.records)
        summary.update(rejected_packets=self.rejected, duplicate_packets=self.duplicates)
        self.host_event("capture.summary", **summary)
        self.path.with_suffix(".summary.json").write_text(json.dumps(summary, indent=2) + "\n")
        print(f"Wynik diagnostyki: {summary['outcome']}. Log: {self.path}", flush=True)
        return summary

    def close(self):
        self.socket.close()
        self.output.close()

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()
