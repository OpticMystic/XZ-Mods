# SPDX-License-Identifier: MIT
"""The real xz-livestems helper against a stand-in provider, both on loopback (Linux host, run in WSL).

The stand-in is builder/live_stems_server.Provider, which speaks live-stems/PROTOCOL.md: control packets,
portmap, mount, NFS and stem files that fill while they are read. The test plays the player's half through
the shared file. Every state of the helper's session machine is driven and checked.

Usage: python3 verify_helper.py HELPER_BINARY
       python3 verify_helper.py HELPER_BINARY --tap     only the packet tap scenario; needs CAP_NET_RAW (root)"""
from __future__ import annotations

import hashlib
import os
import random
import shutil
import socket
import subprocess
import sys
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..", "..", "..")))
from builder import live_stems_proto as proto  # noqa: E402
from builder import live_stems_server as server  # noqa: E402
from bus import Bus, NO_PAGE  # noqa: E402

LOOP = "127.0.0.1"
TAP_PROVIDER = "127.0.0.2"   # the tap scenario: the provider has an address of its own, as on the Link
checks = failures = 0


def check(condition, text):
    global checks, failures
    checks += 1
    if not condition:
        failures += 1
        print(f"FAIL: {text}")
    return condition


def wait_for(predicate, timeout=6.0, step=0.02):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(step)
    return predicate()


def page_pcm(seed: int, role: int, page: int, size: int, noisy: bool) -> bytes:
    if not noisy:
        return bytes([(seed + role * 7 + page) & 0xFF, 0, role, 0]) * (size // 4)
    return random.Random((seed << 20) ^ (role << 12) ^ page).randbytes(size)


class Fixture:
    """A track's four finished stem files, page by page, to publish at will."""

    def __init__(self, bundle: str, frames: int, seed: int, noisy: bool = True, codec: int = 1):
        self.bundle, self.frames, self.seed, self.noisy, self.codec = bundle, frames, seed, noisy, codec
        self.bank = proto.Bank.empty(bundle, frames, codec)
        self.pages = self.bank.page_count

    def pcm(self, role: int, page: int) -> bytes:
        return page_pcm(self.seed, role, page, self.bank.files[role].expanded_bytes(page), self.noisy)

    def publish(self, provider, pages, roles=range(4)):
        with provider.lock:
            for page in pages:
                for role in roles:
                    self.bank.files[role].publish_pcm(page, self.pcm(role, page))


class Lab:
    def __init__(self, helper: str, tag: str, ask_limit: int = 15, silent_ms: int = 10000, tap: bool = False,
                 plain: bool = False, extra_args: tuple = ()):
        # plain: the provider announces as OverCue's server does (28 bytes, no portmap port), and the helper is
        # told where portmap is. Otherwise the announcement carries the port and the helper is told nothing.
        self.plain = plain
        self.name = "Other Stems" if plain else server.DEFAULT_NAME
        base = 30000 + (os.getpid() * 7 + abs(hash(tag))) % 2000
        self.tap = tap
        self.provider_ip = TAP_PROVIDER if tap else LOOP
        if tap:   # the Link's own control port; keep-alives leave from it too, as the app's server sends them
            self.ports = server.Ports(announce=0, portmap=base + 1, mount=base + 2, nfs=base + 3)
            self.helper_control = proto.PORT_CONTROL
        else:
            self.ports = server.Ports(control=base, announce=0, portmap=base + 1, mount=base + 2, nfs=base + 3)
            self.helper_control = base + 4
        self.dir = f"/dev/shm/xz-livestems-test-{os.getpid()}-{tag}"
        os.makedirs(self.dir, exist_ok=True)
        self.bus = Bus(os.path.join(self.dir, "bus"))
        self.log = os.path.join(self.dir, "log")
        self.requests = []
        self.events = []
        self.provider = None
        self.args = [helper, "--bus", self.bus.path, "--log", self.log, "--ask-limit", str(ask_limit), "--silent-ms", str(silent_ms)]
        self.args += ["--iface", "lo"] if tap else ["--unit-ip", LOOP, "--control-port", str(self.helper_control)]
        if plain:
            self.args += ["--portmap-port", str(self.ports.portmap)]
        self.args += list(extra_args)
        self.process = None
        self.start_provider()
        self.start_helper()

    def start_provider(self):
        self.provider = server.Provider(self.provider_ip, self.ports, name=self.name,
                                        log=lambda event, fields: self.events.append((event, fields)), plain_announce=self.plain)
        self.provider.on_request = lambda deck, request: self.requests.append((deck.device, request))
        for device in (1, 2):
            if self.tap:
                self.provider.add_deck(LOOP, device)
            else:
                self.provider.add_deck(LOOP, device, control_port=self.helper_control, announce_port=self.helper_control)
        self.provider.start()

    def stop_provider(self):
        self.provider.close()
        self.provider = None

    def start_helper(self):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:abort_on_error=1", UBSAN_OPTIONS="print_stacktrace=1")
        self.process = subprocess.Popen(self.args, env=env, stderr=subprocess.PIPE)

    def stop_helper(self):
        if self.process and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
        code = self.process.returncode if self.process else None
        stderr = self.process.stderr.read().decode("utf-8", "replace") if self.process else ""
        self.process = None
        return code, stderr

    def close(self, keep=False):
        code, stderr = self.stop_helper()
        if self.provider:
            self.stop_provider()
        self.bus.close(remove=not keep)
        if not keep:
            shutil.rmtree(self.dir, ignore_errors=True)
        return code, stderr

    def state(self, deck):
        return self.bus.session(deck)["state"]

    def requests_of(self, action, deck=None):
        return [r for d, r in self.requests if r.action == action and (deck is None or d == deck)]


def expect_page(lab, fixture, deck, generation, role, page, text):
    status, entry, data = lab.bus.page(deck, generation, role, page)
    ok = status == 0 and entry.get("bytes") == fixture.bank.files[role].expanded_bytes(page)
    if ok:
        pcm = zlib.decompress(data)
        ok = pcm == fixture.pcm(role, page) and hashlib.sha256(pcm).digest() == entry["sha"]
    return check(ok, f"{text}: page {page} of file {role} arrives intact (status {status})")


def scenario_main(helper):
    lab = Lab(helper, "main", plain=True)   # announced as an OverCue server announces itself
    try:
        check(wait_for(lambda: lab.bus.helper()["pid"] == lab.process.pid), "the helper publishes its pid")
        check(wait_for(lambda: lab.bus.helper()["provider_present"]), "the provider's announcement is heard")
        h = lab.bus.helper()
        check(h["unit_ok"] and h["unit_ip"] == LOOP and h["provider_ip"] == LOOP, f"unit and provider addresses {h}")
        check(wait_for(lambda: lab.bus.helper()["provider_name"] == lab.name), "the provider's Link name is taken from its keep-alive")
        check(lab.bus.helper()["provider_device"] == server.DEFAULT_DEVICE, "and its device number")
        check(wait_for(lambda: lab.state(0) == "IDLE" and lab.state(1) == "IDLE"), "both decks idle once a provider is there")

        # Probes are answered; an empty deck says so.
        deck1 = lab.provider.decks[(LOOP, 1)]
        check(wait_for(lambda: deck1.confirmations >= 2), "probes are answered with confirmations the provider accepts")
        check(deck1.confirmed and deck1.confirmed.flags == 0 and deck1.confirmed.key == 0, "an empty deck confirms no track")
        check(deck1.rejected == 0, f"no confirmation was rejected ({deck1.rejected})")

        # A loaded track: confirmed as loaded, nothing asked yet.
        lab.bus.wish(0, generation=7, loaded=1, source=1, slot=3, key=101)
        check(wait_for(lambda: deck1.confirmed and deck1.confirmed.flags == proto.FLAG_LOADED and deck1.confirmed.key == 101
                       and deck1.confirmed.source == 1 and deck1.confirmed.load == 7), "a loaded track is confirmed with its number")
        time.sleep(0.5)
        check(not lab.requests, "nothing is requested before the player asks")
        check(lab.state(0) == "IDLE", "idle with a track loaded")

        # Ask. The provider gets the request with the right fields; the helper waits.
        lab.bus.wish(0, generation=7, loaded=1, source=1, slot=3, key=101, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK)), "an ask reaches the provider")
        request = lab.requests_of(proto.ACTION_ASK)[0]
        # OverCue serves one index per address, the highest-numbered player's: deck 1's track is asked for with
        # player 2 as the receiver (source and track stay deck 1's).
        check((request.source, request.slot, request.key, request.deck) == (1, 3, 101, 2), f"request fields {request}")
        check(request.page == 7, f"to an OverCue provider, 0x1a carries the load sequence ({request.page})")
        # OverCue's current contract: the unit keeps its name and declares itself with OVPC v1 for decks 1 and 2.
        check(wait_for(lambda: set(lab.provider.ovpc) == {1, 2}), f"OVPC v1 for decks 1 and 2 reaches an OverCue provider {lab.provider.ovpc}")
        check(all(o["library"] == 1 and o["slot"] == 3 and not o["direct_aac"] for o in lab.provider.ovpc.values())
              and len({o["session"] for o in lab.provider.ovpc.values()}) == 1, "OVPC: export.pdb at slot 3, one session")
        sent = lab.provider.stats.get("ovpc", 0)
        time.sleep(2.2)
        check(4 <= lab.provider.stats.get("ovpc", 0) - sent <= 6, "OVPC is repeated about once a second for each deck")
        check(lab.state(0) == "ASKED", "asked while the provider has not listed the track")
        check(wait_for(lambda: len(lab.requests_of(proto.ACTION_ASK)) >= 2, timeout=2.5), "the ask is repeated while unanswered")

        # The provider lists the track with nothing published.
        fixture = Fixture("1f5473c6d6721cc2", 300_000, seed=3)
        lab.provider.list_track(deck1, 1, 3, 101, fixture.bank)
        check(wait_for(lambda: lab.state(0) == "LISTED"), "listed once the provider's index names the track")
        s = lab.bus.session(0)
        check(s["bundle"] == fixture.bundle and s["frames"] == 300_000 and s["page_count"] == fixture.pages == 10
              and s["sample_rate"] == 96000 and s["codec"] == 1 and s["generation"] == 7 and s["key"] == 101, f"session describes the bundle {s}")
        asks = len(lab.requests_of(proto.ACTION_ASK))
        time.sleep(1.3)
        check(len(lab.requests_of(proto.ACTION_ASK)) == asks, "no more asks once listed")
        status, _entry, _data = lab.bus.page(0, 7, 0, 0)
        check(status == 1, f"a page that is not published is 'not there yet' ({status})")
        # Deck 2 asks while deck 1's track is listed but has no page yet: toward OverCue it waits, so the provider
        # reads one track from the unit at a time (two readers kill the stock player's file service).
        lab.bus.wish(1, generation=8, loaded=1, source=2, slot=3, key=202, ask=1)
        time.sleep(1.5)
        check(not [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 202] and lab.state(1) == "ASKED",
              "a second deck's ask waits while the first deck's track has no page yet")
        detail = lab.bus.session(1)["detail"]
        check(detail & 15 == 1 and detail >> 4 & 15 == 1, f"and says so on the bus: waiting for deck 1's turn ({detail:#x})")
        # Waiting its turn, deck 2 answers the provider's polls as an empty deck: a provider that looks up every
        # loaded track it sees would otherwise read a second file from the stick.
        deck2 = lab.provider.decks.get((LOOP, 2))
        if deck2 is not None:
            seen = deck2.confirmations
            check(wait_for(lambda: deck2.confirmations > seen, timeout=3) and deck2.confirmed and not deck2.confirmed.key
                  and not deck2.confirmed.flags & proto.FLAG_LOADED, "a deck waiting its turn shows no track to the provider")

        # Pages arrive in order.
        fixture.publish(lab.provider, range(0, 4))
        check(wait_for(lambda: lab.bus.session(0)["published"] == [4, 4, 4, 4]), "published pages are counted per file")
        check(lab.state(0) == "RECEIVING", "receiving")
        time.sleep(1.0)
        check(not [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 202],
              "the second deck still waits while the first deck's track is only partly published")
        lab.bus.wish(1, generation=9, loaded=0)
        check(wait_for(lambda: lab.state(1) == "IDLE"), "deck 2 unloaded again")
        check(all(lab.bus.published(0, f, p) for f in range(4) for p in range(4)) and not lab.bus.published(0, 0, 4), "the bitmap shows exactly the published pages")
        for role in range(4):
            expect_page(lab, fixture, 0, 7, role, 2, "in order")
        status, _e, _d = lab.bus.page(0, 7, 1, 7)
        check(status == 1, "an unpublished page is still 'not there yet'")
        # A page published just now is found by the wish itself, without waiting for the next table poll.
        fixture.publish(lab.provider, [7])
        expect_page(lab, fixture, 0, 7, 1, 7, "published this instant")
        # Wrong wishes.
        check(lab.bus.page(0, 6, 0, 0)[0] == -1, "a wish for another generation is over")
        check(lab.bus.page(0, 7, 4, 0)[0] == -1 and lab.bus.page(0, 7, 0, 10)[0] == -1, "a wish outside the bundle is refused")

        # Bound: the confirmation carries the bundle and the store's counts.
        lab.bus.wish(0, generation=7, loaded=1, source=1, slot=3, key=101, ask=1, bound=1, required=10, resident=4)
        check(wait_for(lambda: deck1.confirmed and deck1.confirmed.flags == proto.FLAG_LOADED | proto.FLAG_BOUND and deck1.confirmed.bundle == fixture.bundle
                       and (deck1.confirmed.total, deck1.confirmed.required, deck1.confirmed.resident) == (10, 10, 4)), "a bound stream is confirmed with bundle and page counts")
        lab.bus.wish(0, generation=7, loaded=1, source=1, slot=3, key=101, ask=1, bound=1, required=10, resident=10)
        check(wait_for(lambda: deck1.confirmed and deck1.confirmed.flags & proto.FLAG_ALL_RESIDENT), "all pages in RAM sets the flag")

        # The rest; complete.
        fixture.publish(lab.provider, range(4, 10))
        check(wait_for(lambda: lab.state(0) == "COMPLETE"), "complete when every page of every file is published")
        check(lab.bus.session(0)["published"] == [10] * 4, "all counted")
        expect_page(lab, fixture, 0, 7, 3, 9, "the short last page")
        check(wait_for(lambda: lab.bus.session(0)["pages_served"] == 6), f"served pages are counted ({lab.bus.session(0)['pages_served']})")
        # Read ahead (2026-11-27): after page p of a stem file the helper reads page p + 1 while the player works, so
        # the next wish needs no network read, and arrives intact.
        # Pages 8 and 9 of file 0: 9 is the last, so nothing is read ahead after it and the count below is exact.
        expect_page(lab, fixture, 0, 7, 0, 8, "read ahead: the first page")
        time.sleep(0.5)
        reads = lab.provider.stats["nfs_reads"]
        expect_page(lab, fixture, 0, 7, 0, 9, "read ahead: the next page, from the helper's memory")
        time.sleep(0.3)
        check(lab.provider.stats["nfs_reads"] == reads, f"answered without a network read ({lab.provider.stats['nfs_reads'] - reads} reads)")

        # Track change: the session starts over, old wishes are over. OverCue has no cancel (action 3 is LOOKUP
        # there): it learns of the change from the deck's own status, so nothing is sent.
        lab.bus.wish(0, generation=8, loaded=1, source=1, slot=2, key=202)
        time.sleep(0.6)
        check(not lab.requests_of(proto.ACTION_CANCEL), "no action 3 is ever sent to an OverCue provider")
        check(wait_for(lambda: lab.state(0) == "IDLE" and lab.bus.session(0)["generation"] == 8 and not lab.bus.session(0)["bundle"]), "idle for the new track")
        check(not lab.bus.published(0, 0, 0), "the bitmap is cleared")
        check(lab.bus.page(0, 7, 0, 0)[0] == -1, "a wish of the old track is over")
        check(lab.bus.helper()["rpc_timeouts"] == 0, "no RPC call timed out on loopback")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_two_decks_and_order(helper):
    lab = Lab(helper, "two")
    try:
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        deck1, deck2 = lab.provider.decks[(LOOP, 1)], lab.provider.decks[(LOOP, 2)]
        big = Fixture("aaaaaaaaaaaaaaaa", 400 * 32768, seed=1, noisy=False)   # 400 pages, tiny when compressed
        small = Fixture("bbbbbbbbbbbbbbbb", 3 * 32768 + 100, seed=2)
        lab.bus.wish(0, generation=3, loaded=1, source=1, slot=3, key=11, ask=1)
        lab.bus.wish(1, generation=4, loaded=1, source=1, slot=2, key=22, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK, 1) and lab.requests_of(proto.ACTION_ASK, 2)), "both decks' asks arrive, each under its own deck number")
        lab.provider.list_track(deck1, 1, 3, 11, big.bank)
        lab.provider.list_track(deck2, 1, 2, 22, small.bank)
        check(wait_for(lambda: lab.state(0) == "LISTED" and lab.state(1) == "LISTED"), "both listed")
        check(lab.bus.session(0)["page_count"] == 400 and lab.bus.session(1)["page_count"] == 4, "each deck sees its own bundle")
        small.publish(lab.provider, range(4))
        big.publish(lab.provider, range(0, 30))
        check(wait_for(lambda: lab.state(1) == "COMPLETE" and lab.bus.session(0)["published"][0] == 30), "one deck completes while the other receives")
        expect_page(lab, small, 1, 4, 2, 3, "deck 2")
        expect_page(lab, big, 0, 3, 0, 29, "deck 1")
        # Out of order: pages far beyond the frontier are found (around the playhead at once, the rest by the walk).
        big.publish(lab.provider, range(350, 360))
        lab.bus.wish(0, generation=3, loaded=1, source=1, slot=3, key=11, ask=1, want_page=352)
        check(wait_for(lambda: lab.bus.published(0, 0, 352) and lab.bus.published(0, 2, 359), timeout=4), "pages published around the playhead, out of order, are seen")
        expect_page(lab, big, 0, 3, 1, 355, "out of order")
        big.publish(lab.provider, range(200, 205))
        check(wait_for(lambda: lab.bus.published(0, 3, 204), timeout=8), "pages published elsewhere are found by the walk over the table")
        # The playhead waits on an unpublished page: the provider is told which page, about every 2 s.
        lab.bus.wish(0, generation=3, loaded=1, source=1, slot=3, key=11, ask=1, want_page=120)
        check(wait_for(lambda: [r for r in lab.requests_of(proto.ACTION_PAGE, 1) if r.page == 120], timeout=5), "an unpublished page under the playhead is asked for by number")
        hints = len(lab.requests_of(proto.ACTION_PAGE, 1))
        big.publish(lab.provider, range(118, 125))
        check(wait_for(lambda: lab.bus.published(0, 0, 120), timeout=4), "and seen once published")
        time.sleep(2.5)
        check(len(lab.requests_of(proto.ACTION_PAGE, 1)) <= hints + 1, "no more page requests once it is there")
        # Unloading one deck leaves the other alone.
        lab.bus.wish(1)
        check(wait_for(lambda: lab.state(1) == "IDLE" and lab.requests_of(proto.ACTION_CANCEL, 2)), "unload cancels deck 2")
        check(lab.state(0) == "RECEIVING", "deck 1 keeps receiving")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_refused_and_retry(helper):
    lab = Lab(helper, "refuse", ask_limit=2)
    try:
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        lab.bus.wish(0, generation=1, loaded=1, source=1, slot=3, key=5, ask=1)
        check(wait_for(lambda: lab.state(0) == "REFUSED", timeout=5), "a track the provider never lists ends as refused")
        check(len(lab.requests_of(proto.ACTION_ASK)) == 2, f"exactly the allowed number of asks ({len(lab.requests_of(proto.ACTION_ASK))})")
        time.sleep(1.2)
        check(lab.state(0) == "REFUSED" and len(lab.requests_of(proto.ACTION_ASK)) == 2, "it stays refused and silent")
        # A second try on the same track.
        fixture = Fixture("cccccccccccccccc", 40_000, seed=9)
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 1, 3, 5, fixture.bank)
        lab.bus.wish(0, generation=1, loaded=1, source=1, slot=3, key=5, ask=2)
        check(wait_for(lambda: lab.state(0) == "LISTED"), "another try is taken up")
        # Not wanted any more: back to idle, the provider is told.
        lab.bus.wish(0, generation=1, loaded=1, source=1, slot=3, key=5, ask=0)
        check(wait_for(lambda: lab.state(0) == "IDLE" and lab.requests_of(proto.ACTION_CANCEL)), "withdrawing the wish cancels")
        # A track without a library number cannot be asked for.
        lab.bus.wish(0, generation=2, loaded=0, key=0, ask=1)
        time.sleep(0.6)
        check(lab.state(0) == "IDLE" and len(lab.requests_of(proto.ACTION_ASK)) == 3, "no ask without a track number")
        # Unusable provider files end in an error, not a crash.
        broken = Fixture("dddddddddddddddd", 40_000, seed=4)
        broken.bank.files[1].head[8:12] = b"\0\1\0\0"   # another page size in one file's header
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 1, 3, 6, broken.bank)
        lab.bus.wish(0, generation=3, loaded=1, source=1, slot=3, key=6, ask=1)
        check(wait_for(lambda: lab.state(0) == "ERROR"), "a stem file that does not fit the index is an error")
        check("header" in lab.bus.session(0)["error"], f"with a reason ({lab.bus.session(0)['error']!r})")
        check(lab.bus.page(0, 3, 0, 0)[0] == -1, "and its pages are refused")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_server_queue_status(helper):
    """The XZ Mods app's server sends its own queue status (proto.announce_queue, beside the plain announcement): a job
    it works on is waited for, one it says failed ends at once in an error, and one that leaves its queue (or never
    enters it) times out instead of waiting in silence."""
    lab = Lab(helper, "queue", ask_limit=15, extra_args=("--wait-s", "3"))
    deck1 = lambda: lab.provider.decks[(LOOP, 1)]  # noqa: E731
    try:
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        lab.provider.queue = {LOOP: [(1, 1, 3, proto.QUEUE_READING, 5, 0, 0)]}
        lab.bus.wish(0, generation=1, loaded=1, source=1, slot=3, key=5, ask=1)
        check(wait_for(lambda: lab.state(0) == "ASKED"), "asked")
        time.sleep(5.0)
        check(lab.state(0) == "ASKED", f"a job the server lists as reading the track is waited for past the wait ({lab.state(0)})")
        check(lab.bus.session(0)["detail"] & 0xF == 0, "reading shows no queue or separation phase (READING TRACK stays)")
        started = time.monotonic()
        lab.provider.queue = {}
        check(wait_for(lambda: lab.state(0) == "REFUSED", timeout=8), "a job that left the server's queue unlisted times out")
        took = time.monotonic() - started
        check(2.5 <= took <= 5.0, f"after the wait counted from its last entry ({took:.1f} s)")
        # The server failed the track: a failed entry from before this ask is not believed for 1.5 s, then it is.
        lab.provider.queue = {LOOP: [(1, 1, 3, proto.QUEUE_FAILED, 5, 0, 0)]}
        lab.bus.wish(0, generation=1, loaded=1, source=1, slot=3, key=5, ask=2)
        check(wait_for(lambda: lab.state(0) == "ASKED"), "asked again")
        time.sleep(0.8)
        check(lab.state(0) == "ASKED", "a failed entry right after the ask can be the earlier job's")
        check(wait_for(lambda: lab.state(0) == "ERROR", timeout=4), "the server's failure ends the ask in an error at once")
        check("could not prepare" in lab.bus.session(0)["error"], f"with the reason ({lab.bus.session(0)['error']!r})")
        # Listed, then the job leaves the server's queue before it is whole: an error, not a wait for ever.
        fixture = Fixture("eeeeeeeeeeeeeeee", 300_000, seed=3)
        fixture.publish(lab.provider, range(2))
        lab.provider.queue = {LOOP: [(1, 1, 3, proto.QUEUE_PROCESSING, 7, 2, fixture.pages)]}
        lab.provider.list_track(deck1(), 1, 3, 7, fixture.bank)
        lab.bus.wish(0, generation=2, loaded=1, source=1, slot=3, key=7, ask=1)
        check(wait_for(lambda: lab.state(0) == "RECEIVING"), "listed and receiving")
        time.sleep(4.0)
        check(lab.state(0) == "RECEIVING", "a job in the queue is received as long as it takes")
        lab.provider.queue = {}
        check(wait_for(lambda: lab.state(0) == "ERROR", timeout=8), "a job that left the queue unfinished ends in an error")
        check("stopped working" in lab.bus.session(0)["error"], f"with the reason ({lab.bus.session(0)['error']!r})")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_provider_lost(helper):
    lab = Lab(helper, "lost", silent_ms=1500)
    try:
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        fixture = Fixture("eeeeeeeeeeeeeeee", 8 * 32768, seed=5)
        lab.bus.wish(0, generation=9, loaded=1, source=2, slot=3, key=77, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK)), "asked")
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 77, fixture.bank)
        fixture.publish(lab.provider, range(0, 3))
        check(wait_for(lambda: lab.bus.session(0)["published"] == [3] * 4), "receiving")
        expect_page(lab, fixture, 0, 9, 0, 1, "before the loss")
        # The provider goes away.
        lab.stop_provider()
        started = time.monotonic()
        # File 1, page 2: not the page the helper read ahead after file 0's page 1 (that one may be served from its
        # memory, checked bytes and all, which is right).
        status, _e, _d = lab.bus.page(0, 9, 1, 2, timeout=6)
        check(status == 1, f"a page wish while the provider does not answer is 'not there yet' ({status})")
        check(time.monotonic() - started < 4.5, "and is answered within the player's patience")
        check(wait_for(lambda: lab.state(0) == "LOST" and not lab.bus.helper()["provider_present"], timeout=6), "the session says the provider is lost")
        check(lab.bus.session(0)["bundle"] == fixture.bundle and lab.bus.published(0, 0, 2), "what was known stays known")
        started = time.monotonic()
        check(lab.bus.page(0, 9, 0, 2)[0] == 1 and time.monotonic() - started < 0.5, "wishes are answered at once while it is away")
        # It comes back with the same bundle: carry on.
        lab.requests.clear()
        lab.start_provider()
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK), timeout=6), "the track is asked for again when the provider returns")
        fixture.publish(lab.provider, range(3, 8))
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 77, fixture.bank)
        check(wait_for(lambda: lab.state(0) == "COMPLETE", timeout=8), "the same bundle carries on to completion")
        expect_page(lab, fixture, 0, 9, 2, 6, "after the return")
        # It comes back offering something else: the stems end for this track.
        lab.stop_provider()
        check(wait_for(lambda: not lab.bus.helper()["provider_present"], timeout=6), "lost again")
        lab.bus.wish(0, generation=10, loaded=1, source=2, slot=3, key=78, ask=1)
        first = Fixture("ffffffffffffffff", 2 * 32768, seed=6)
        lab.start_provider()
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 78, first.bank)
        check(wait_for(lambda: lab.state(0) == "LISTED", timeout=8), "a new track is listed by the returned provider")
        lab.stop_provider()
        check(wait_for(lambda: lab.state(0) == "LOST", timeout=6), "lost while listed")
        other = Fixture("0123456789abcdef", 2 * 32768, seed=7)
        lab.start_provider()
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 78, other.bank)
        check(wait_for(lambda: lab.state(0) == "ERROR", timeout=8), "another bundle for the same track ends the session")
        check("another bundle" in lab.bus.session(0)["error"], f"with the reason ({lab.bus.session(0)['error']!r})")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_lossy_reads(helper):
    """Several reads in flight (2026-11-27): every page intact while the file service loses answers, and every
    page of a lossless run read with no retry at all."""
    lab = Lab(helper, "lossy")
    try:
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        fixture = Fixture("1111222233334444", 12 * 32768, seed=11)
        lab.bus.wish(0, generation=21, loaded=1, source=2, slot=3, key=91, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK)), "asked")
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 91, fixture.bank)
        fixture.publish(lab.provider, range(0, 12))
        check(wait_for(lambda: lab.state(0) == "COMPLETE", timeout=8), "listed and complete")
        started = time.monotonic()
        ok = all(expect_page(lab, fixture, 0, 21, role, page, "lossless") for page in (0, 1, 2, 3) for role in range(3))
        check(ok and lab.provider.stats["reads_dropped"] == 0, "lossless: twelve pages intact")
        print(f"  timing: lossless: 12 pages {time.monotonic() - started:.2f} s")
        lab.provider.drop_reads_every = 5
        started = time.monotonic()
        ok = all(expect_page(lab, fixture, 0, 21, role, page, "one answer in five lost") for page in (5, 6, 7, 8) for role in range(3))
        dropped = lab.provider.stats["reads_dropped"]
        check(ok and dropped >= 5, f"one answer in five lost: twelve pages intact ({dropped} answers lost)")
        print(f"  timing: one answer in five lost: 12 pages {time.monotonic() - started:.2f} s")
        lab.provider.drop_reads_every = 0
        check(lab.state(0) == "COMPLETE", "the session carries on")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_big_reads(helper):
    """A file service that answers 32 KB a call is read 32 KB a call (four times fewer calls); one that answers 8 KB,
    as NFS version 2 allows, is read 8 KB a call after its first short answer (scenario_main and the rest)."""
    lab = Lab(helper, "big")
    try:
        lab.provider.read_cap = 32768
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        fixture = Fixture("5555666677778888", 8 * 32768, seed=12)
        lab.bus.wish(0, generation=31, loaded=1, source=2, slot=3, key=93, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK)), "asked")
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 93, fixture.bank)
        fixture.publish(lab.provider, range(0, 8))
        check(wait_for(lambda: lab.state(0) == "COMPLETE", timeout=8), "listed and complete")
        before = lab.provider.stats["nfs_reads"]
        ok = all(expect_page(lab, fixture, 0, 31, role, 0, "32 KB reads") for role in range(3))
        calls = lab.provider.stats["nfs_reads"] - before
        # 8 KB a call even where the service allows more (2026-11-27: OverCue answers one call at a time, so bigger
        # calls bought nothing, and the deeper pipeline coincided with later asks never published). Three pages asked
        # and the next of each file read ahead: about 96 calls.
        check(ok and calls >= 48, f"three pages intact, 8 KB a call: {calls} calls (32 KB calls would take about 12-24)")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_second_job(helper):
    """A deck's second track in one helper's life (2026-11-27: on the unit r146/r147 got OverCue's first job of a
    session and never saw the next one listed): the first track read whole, pages read ahead, then another track on
    the same deck is listed and read as the first was."""
    lab = Lab(helper, "second")
    try:
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        first = Fixture("9999aaaabbbbcccc", 10 * 32768, seed=21)
        lab.bus.wish(0, generation=41, loaded=1, source=1, slot=3, key=301, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK)), "first asked")
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 1, 3, 301, first.bank)
        first.publish(lab.provider, range(0, 10))
        check(wait_for(lambda: lab.state(0) == "COMPLETE", timeout=8), "first listed and complete")
        ok = all(expect_page(lab, first, 0, 41, role, page, "first track") for page in range(10) for role in range(3))
        check(ok, "first track: every page intact")
        lab.requests.clear()
        second = Fixture("ddddeeeeffff0000", 6 * 32768, seed=22)
        lab.bus.wish(0, generation=42, loaded=1, source=1, slot=3, key=302, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK)), "second asked")
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 1, 3, 302, second.bank)
        second.publish(lab.provider, range(0, 6))
        check(wait_for(lambda: lab.state(0) == "COMPLETE" and lab.bus.session(0)["bundle"] == second.bundle, timeout=8),
              f"second listed and complete ({lab.state(0)})")
        ok = all(expect_page(lab, second, 0, 42, role, page, "second track") for page in range(6) for role in range(3))
        check(ok, "second track: every page intact")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_lifetime(helper):
    lab = Lab(helper, "life")
    try:
        check(wait_for(lambda: lab.bus.helper()["pid"] == lab.process.pid), "running")
        # A helper started before any provider exists, with a wish already waiting, asks when one appears.
        lab.stop_provider()
        lab.stop_helper()
        lab.bus.wish(0, generation=5, loaded=1, source=1, slot=3, key=9, ask=1)
        lab.start_helper()
        check(wait_for(lambda: lab.bus.helper()["pid"] == lab.process.pid and lab.state(0) == "LOST"), "a wish that waits without a provider")
        lab.start_provider()
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK), timeout=6), "is asked for as soon as a provider is heard")
        # The player takes the shared file away: the helper leaves by itself.
        import struct
        struct.pack_into("<I", lab.bus.map, 0, 0)
        check(wait_for(lambda: lab.process.poll() is not None, timeout=3), "the helper exits when the shared file is withdrawn")
        check(lab.process.returncode == 0, f"with exit code 0 ({lab.process.returncode})")
        # A request the provider does not know the deck of is refused there (names are never borrowed).
        missing = subprocess.run([helper, "--bus", os.path.join(lab.dir, "none")], capture_output=True)
        check(missing.returncode == 3, "without a shared file the helper does not start")
        usage = subprocess.run([helper, "--nonsense"], capture_output=True)
        check(usage.returncode == 2, "unknown options are refused")
    finally:
        lab.close()


def scenario_two_providers_one_address(helper):
    """OverCue Desktop's live server and the XZ Mods app's server on one computer: both announce to the unit
    from the same address (OverCue's announces to every address it was given). The helper keeps them apart by
    port and takes the one that announces itself for this unit."""
    lab = Lab(helper, "pair", silent_ms=1500, plain=True)   # announces as OverCue's does; lists nothing
    ours = None
    try:
        check(wait_for(lambda: lab.bus.helper()["provider_present"]), "a provider that announces as OverCue's does is taken when it is the only one")
        other = lab.provider.decks[(LOOP, 1)]
        check(wait_for(lambda: other.confirmations >= 1), "and its probes are answered")
        lab.bus.wish(0, generation=1, loaded=1, source=1, slot=3, key=50, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK)), "a deck's ask goes to it")
        # The app's server starts at the same address, on ports of its own.
        base = lab.ports.control + 10
        asked = []
        ours = server.Provider(LOOP, server.Ports(control=base, announce=0, portmap=base + 1, mount=base + 2, nfs=base + 3))
        ours.on_request = lambda deck, request: asked.append((deck.device, request))
        for device in (1, 2):
            ours.add_deck(LOOP, device, control_port=lab.helper_control, announce_port=lab.helper_control)
        ours.start()
        check(wait_for(lambda: [r for _d, r in asked if r.action == proto.ACTION_ASK and r.key == 50], timeout=6),
              "the server that announces itself for the unit takes over, and the track is asked for there")
        check(wait_for(lambda: lab.bus.helper()["provider_name"] == server.DEFAULT_NAME), "its name is shown")
        fixture = Fixture("9a9a9a9a9a9a9a9a", 3 * 32768 + 50, seed=8)
        ours.list_track(ours.decks[(LOOP, 1)], 1, 3, 50, fixture.bank)
        with ours.lock:
            for page in range(fixture.pages):
                for role in range(4):
                    fixture.bank.files[role].publish_pcm(page, fixture.pcm(role, page))
        check(wait_for(lambda: lab.state(0) == "COMPLETE"), "and served by it")
        expect_page(lab, fixture, 0, 1, 2, 1, "from the unit's own server")
        # Both keep announcing. Nothing flips: no request, no confirmation and no name goes to the other one.
        requests, confirmations = len(lab.requests), other.confirmations
        ovpc_before = lab.provider.stats.get("ovpc", 0)
        mine = ours.decks[(LOOP, 1)].confirmations
        time.sleep(2.5)
        check(len(lab.requests) == requests, f"the other provider gets no more requests ({len(lab.requests) - requests})")
        # A provider not in use gets no answers and no OVPC: shown the unit as supported, it would read tracks from
        # the stock file service next to the provider in use, and two readers kill the stock player.
        check(other.confirmations == confirmations, f"its polls get no answer ({other.confirmations - confirmations})")
        check(lab.provider.stats.get("ovpc", 0) == ovpc_before, "and no OVPC")
        check(ours.decks[(LOOP, 1)].confirmations >= mine + 2, "while the unit's own server is answered")
        check(lab.bus.helper()["provider_name"] == server.DEFAULT_NAME and lab.state(0) == "COMPLETE", "and the session stays as it is")
        check(lab.bus.helper()["rpc_timeouts"] == 0, "no RPC call went to the wrong file service")
        # The app's server stops: after the silence the provider that is left is taken again. What the unit
        # already has of the track stays (a finished session is not asked for again).
        ours.close()
        check(wait_for(lambda: lab.bus.helper()["provider_name"] == lab.name, timeout=8), "when it goes, the provider that is left is taken")
        check(other.confirmations > confirmations, "and its probes are answered")
        check(lab.state(0) == "COMPLETE" and lab.bus.published(0, 0, fixture.pages - 1), "what the unit has of the track stays")
        lab.bus.wish(1, generation=2, loaded=1, source=2, slot=3, key=60, ask=1)
        check(wait_for(lambda: [r for r in lab.requests_of(proto.ACTION_ASK, 2) if r.key == 60], timeout=4), "and a new ask goes to it")
    finally:
        if ours:
            ours.close()
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def tap_allowed() -> bool:
    try:
        socket.socket(socket.AF_PACKET, socket.SOCK_RAW, 0).close()
        return True
    except (AttributeError, OSError):
        return False


def drain(sock) -> list:
    packets = []
    while True:
        try:
            packets.append(sock.recvfrom(65536))
        except (BlockingIOError, ConnectionRefusedError):
            return packets


def scenario_tap(helper):
    """The unit's own arrangement, on loopback: something else (the stock player) owns the Link ports at the
    unit's address, the provider has another address, and the helper hears the provider through a packet tap
    and answers from a port of its own."""
    stock = {}
    for port in (proto.PORT_ANNOUNCE, proto.PORT_CONTROL):   # the stock player's sockets
        stock[port] = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        stock[port].bind((LOOP, port))
        stock[port].setblocking(False)
    lab = Lab(helper, "tap", silent_ms=1500, tap=True)
    try:
        check(wait_for(lambda: lab.bus.helper()["pid"] == lab.process.pid), "the helper runs with a packet tap")
        check(wait_for(lambda: lab.bus.helper()["provider_present"]), "the provider's announcement is heard through the tap")
        h = lab.bus.helper()
        check(h["unit_ok"] and h["unit_ip"] == LOOP and h["provider_ip"] == TAP_PROVIDER, f"the unit's address from the interface, the provider's from its packets {h}")
        check(wait_for(lambda: lab.bus.helper()["provider_name"] == server.DEFAULT_NAME), "its keep-alive on port 50000 is heard too")
        deck1 = lab.provider.decks[(LOOP, 1)]
        check(wait_for(lambda: deck1.confirmations >= 2), "probes heard through the tap are answered")
        check(deck1.rejected == 0, f"and accepted ({deck1.rejected} rejected)")
        lab.bus.wish(0, generation=7, loaded=1, source=1, slot=3, key=101, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK)), "an ask reaches the provider")
        fixture = Fixture("1f5473c6d6721cc2", 300_000, seed=3)
        lab.provider.list_track(deck1, 1, 3, 101, fixture.bank)
        fixture.publish(lab.provider, range(fixture.pages))
        check(wait_for(lambda: lab.state(0) == "COMPLETE"), "the track is listed and read to the end")
        for role in range(4):
            expect_page(lab, fixture, 0, 7, role, 5, "through the tap")
        check(lab.bus.helper()["rpc_timeouts"] == 0, "no RPC call timed out")
        # The tap only listens: the port's owner still gets every packet, and none from the helper.
        control, alive = drain(stock[proto.PORT_CONTROL]), drain(stock[proto.PORT_ANNOUNCE])
        check(len(control) >= 4 and all(src[0] == TAP_PROVIDER for _data, src in control), f"the owner of port 50002 still receives the provider's packets ({len(control)})")
        check(len(alive) >= 1 and all(src[0] == TAP_PROVIDER for _data, src in alive), f"and the owner of port 50000 its keep-alives ({len(alive)})")
        # Packets on the same interface that are not addressed to the unit are not the unit's provider.
        lab.stop_provider()
        check(wait_for(lambda: not lab.bus.helper()["provider_present"], timeout=6), "the provider is gone")
        other = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        other.bind(("127.0.0.4", 0))
        try:
            for _ in range(8):
                other.sendto(proto.announce(socket.inet_aton("127.0.0.4")), ("127.0.0.3", proto.PORT_CONTROL))
                time.sleep(0.2)
            check(not lab.bus.helper()["provider_present"], "an announcement to another address on the interface is not taken")
            for _ in range(8):
                other.sendto(proto.announce(socket.inet_aton("127.0.0.4")), (LOOP, proto.PORT_CONTROL))
                time.sleep(0.2)
            check(wait_for(lambda: lab.bus.helper()["provider_present"] and lab.bus.helper()["provider_ip"] == "127.0.0.4", timeout=2),
                  "the same announcement addressed to the unit is")
        finally:
            other.close()
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")
        for s in stock.values():
            s.close()


def scenario_greedy_provider(helper):
    """An OverCue-type provider that reads every track it learns about at once: each track a poll answer shows as
    loaded and each track asked for starts a 4 s read of the stick, all in parallel. Like the owner's phone it
    lists the track and publishes its first pages 1.5 s into the read, and the rest when the read is over. The stock XZ dies under two readers, so at no moment may two reads
    overlap: not when the provider first appears with both decks loaded, not after the provider restarts, not
    when both decks load new tracks at the same moment."""
    lab = Lab(helper, "greedy", silent_ms=1500, plain=True)
    fixtures = {}
    reads = {}          # key -> [start, end]
    worst = [0]

    def serve(until):
        while time.monotonic() < until:
            now = time.monotonic()
            provider = lab.provider
            if provider is not None:
                seen = {r.key for r in lab.requests_of(proto.ACTION_ASK)}
                for n in (1, 2):
                    deck = provider.decks.get((LOOP, n))
                    if deck is not None and deck.confirmed and deck.confirmed.key:
                        seen.add(deck.confirmed.key)
                for key in seen:
                    if key in fixtures and key not in reads:
                        reads[key] = [now, now + 4.0]
                for key, (start, end) in reads.items():
                    f = fixtures[key][0]
                    if now >= start + 1.5 and fixtures[key][1] is False:
                        provider.list_track(provider.decks[(LOOP, 1)], fixtures[key][2], 3, key, f.bank)
                        f.publish(provider, range(0, 3))
                        fixtures[key][1] = "listed"
                    if now >= end and fixtures[key][1] == "listed":
                        f.publish(provider, range(3, f.pages))
                        fixtures[key][1] = True
                busy = sum(1 for start, end in reads.values() if start <= now < end)
                worst[0] = max(worst[0], busy)
            time.sleep(0.05)

    def track(key, source, bundle, seed):
        fixtures[key] = [Fixture(bundle, 6 * 32768, seed=seed), False, source]

    try:
        lab.stop_provider()
        track(31, 1, "3131313131313131", 31)
        track(32, 2, "3232323232323232", 32)
        lab.bus.wish(0, generation=31, loaded=1, source=1, slot=3, key=31, ask=1)
        lab.bus.wish(1, generation=32, loaded=1, source=2, slot=3, key=32, ask=1)
        time.sleep(0.5)
        lab.start_provider()   # appears with both decks loaded and asking
        serve(time.monotonic() + 14)
        check(lab.state(0) in ("LISTED", "RECEIVING", "COMPLETE") and lab.state(1) in ("LISTED", "RECEIVING", "COMPLETE"),
              f"a provider appearing with both decks loaded serves both ({lab.state(0)}, {lab.state(1)})")
        check(worst[0] == 1, f"one read of the stick at a time ({worst[0]} at once)")
        # The provider restarts (the phone app reopened): its jobs are gone, the decks ask again.
        lab.stop_provider()
        check(wait_for(lambda: not lab.bus.helper()["provider_present"], timeout=6), "the provider is gone")
        lab.requests.clear()
        reads.clear()
        for key in fixtures:
            fixtures[key][0] = Fixture(fixtures[key][0].bundle, 6 * 32768, seed=key)
            fixtures[key][1] = False
        lab.start_provider()
        serve(time.monotonic() + 14)
        check(worst[0] == 1, f"after a provider restart, still one read at a time ({worst[0]})")
        # Both decks load new tracks at the same moment.
        track(41, 1, "4141414141414141", 41)
        track(42, 2, "4242424242424242", 42)
        lab.bus.wish(0, generation=41, loaded=1, source=1, slot=3, key=41, ask=1)
        lab.bus.wish(1, generation=42, loaded=1, source=2, slot=3, key=42, ask=1)
        serve(time.monotonic() + 14)
        check(lab.state(0) in ("LISTED", "RECEIVING", "COMPLETE") and lab.state(1) in ("LISTED", "RECEIVING", "COMPLETE"),
              f"two new tracks at once are both served ({lab.state(0)}, {lab.state(1)})")
        check(worst[0] == 1, f"and read one at a time ({worst[0]})")
    finally:
        lab.close()


ANSWERED, NOT_ANSWERING, BROADCAST, SEVERAL, VALID = 0x01, 0x02, 0x04, 0x08, 0x80


class SharedPortServer:
    """An OverCue-type server on a computer where another program shares its control port: it announces from
    (ip, port) and polls the unit once it has an OVPC, but every unicast datagram to (ip, port) is taken by the
    other program. The broadcast address of its network is BROADCAST_IP here (loopback has no broadcast)."""

    def __init__(self, ip: str, port: int, unit_port: int, broadcast_ip: str | None):
        self.ip, self.port, self.unit_port = ip, port, unit_port
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((ip, port))
        self.sock.setblocking(False)
        self.bsock = None
        if broadcast_ip:
            self.bsock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.bsock.bind((broadcast_ip, port))
            self.bsock.setblocking(False)
        self.stolen = self.by_broadcast = 0
        self.answers = False  # True: the other program let go of the port; unicast reaches it (round 6)
        self.ovpc_at = None
        self.kinds = []      # (time, sub-type) of every packet that reached it by broadcast
        self.first_sent = None
        self.next_announce = self.next_probe = 0.0

    def step(self, now: float) -> None:
        for _ in range(64):
            try:
                data, src = self.sock.recvfrom(2048)
            except BlockingIOError:
                break
            if not self.answers:
                self.stolen += 1
            elif proto.parse_ovpc(data, src[0]) and self.ovpc_at is None:
                self.ovpc_at = now
        while self.bsock:
            try:
                data, src = self.bsock.recvfrom(2048)
            except BlockingIOError:
                break
            self.by_broadcast += 1
            if len(data) > 11:
                self.kinds.append((now, data[11]))
            if proto.parse_ovpc(data, src[0]) and self.ovpc_at is None:
                self.ovpc_at = now
        if now >= self.next_announce:
            self.next_announce = now + 0.265
            self.sock.sendto(proto.announce(socket.inet_aton(self.ip), 0), (LOOP, self.unit_port))
            if self.first_sent is None:
                self.first_sent = now
        if self.ovpc_at is not None and now >= self.next_probe:   # OverCue polls a player it supports
            self.next_probe = now + 0.5
            self.sock.sendto(proto.probe(1, socket.inet_aton(self.ip), os.urandom(8)), (LOOP, self.unit_port))

    def close(self) -> None:
        self.sock.close()
        if self.bsock:
            self.bsock.close()


def scenario_connected_sign_and_broadcast(helper):
    """The connected sign answers "has the server answered this unit", not "is it heard"; a server heard but not
    answering for 5 s gets the broadcast fallback; a second OverCue-type server stops it at once."""
    timings = {}
    # 1. A server that answers (the XZ Mods app's stand-in probes the unit about every 0.5 s).
    lab = Lab(helper, "answer")
    try:
        lab.stop_provider()
        time.sleep(0.3)
        t0 = time.monotonic()
        lab.start_provider()
        check(wait_for(lambda: lab.bus.helper()["provider_present"], timeout=4), "answering server heard")
        timings["answering: heard"] = time.monotonic() - t0
        check(wait_for(lambda: lab.bus.helper()["provider_flags"] & ANSWERED, timeout=4), "answering server: ANSWERED set")
        timings["answering: answered (dot white)"] = time.monotonic() - t0
        flags = lab.bus.helper()["provider_flags"]
        check(flags & VALID and not flags & (NOT_ANSWERING | BROADCAST), f"answering server: no fallback ({flags:#x})")
        lab.stop_provider()
        t1 = time.monotonic()
        check(wait_for(lambda: not lab.bus.helper()["provider_present"], timeout=15), "answering server: lost")
        timings["answering: lost after it stopped (silent 10 s)"] = time.monotonic() - t1
    finally:
        lab.close()
    # 2. A server heard but never reached by unicast, then a second server, then the second gone again.
    base = 33000 + (os.getpid() * 13) % 1500
    unit_port, server_port, broadcast = base, base + 1, "127.0.0.9"
    lab = Lab(helper, "shared", silent_ms=3000, plain=True, extra_args=("--broadcast-ip", broadcast))
    lab.stop_provider()
    # The Lab's helper listens on its own control port; restart it on ours.
    lab.stop_helper()
    lab.args[lab.args.index("--control-port") + 1] = str(unit_port)
    lab.start_helper()
    main_server = SharedPortServer("127.0.0.2", server_port, unit_port, broadcast)
    second = None
    try:
        def run_until(predicate, timeout):
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                now = time.monotonic()
                main_server.step(now)
                if second:
                    second.step(now)
                if predicate():
                    return True
                time.sleep(0.01)
            return False

        flags = lambda: lab.bus.helper()["provider_flags"]  # noqa: E731
        check(run_until(lambda: lab.bus.helper()["provider_present"], 4), "shared-port server heard")
        t0 = main_server.first_sent
        timings["not answering: heard (dot grey ring)"] = time.monotonic() - t0
        run_until(lambda: False, 3.0)
        check(not flags() & (ANSWERED | NOT_ANSWERING), f"3 s in: neither answered nor given up ({flags():#x})")
        check(main_server.stolen > 0 and main_server.by_broadcast == 0, f"unicast taken by the other program ({main_server.stolen}), nothing broadcast yet")
        check(run_until(lambda: flags() & NOT_ANSWERING, 4), "NOT ANSWERING after about 5 s")
        timings["not answering: NOT ANSWERING (dot red ring)"] = time.monotonic() - t0
        check(run_until(lambda: main_server.ovpc_at is not None, 3), "the OVPC reaches the server by broadcast")
        timings["broadcast: first OVPC received by broadcast"] = main_server.ovpc_at - t0
        check(run_until(lambda: flags() & ANSWERED, 3), "the server answers once it hears the broadcast OVPC")
        timings["broadcast: answered (dot white)"] = time.monotonic() - t0
        check(flags() & BROADCAST, f"BROADCAST flag while it is in use ({flags():#x})")
        run_until(lambda: False, 1.5)
        kinds = {k for _, k in main_server.kinds}
        check(0x01 in kinds and 0x09 in kinds, f"OVPC and poll answers both arrive by broadcast (sub-types {sorted(kinds)})")
        # A request by broadcast too: a deck asks.
        lab.bus.wish(0, generation=7, loaded=1, source=1, slot=3, key=77, ask=1)
        check(run_until(lambda: any(k == 0x06 for _, k in main_server.kinds), 3), "a request arrives by broadcast")
        # A second OverCue-type server appears: the broadcast stops at once.
        second = SharedPortServer("127.0.0.3", server_port, unit_port, None)
        t2 = time.monotonic()
        check(run_until(lambda: not flags() & BROADCAST, 3), "a second server stops the broadcast")
        late = [t for t, _ in main_server.kinds if t >= t2]
        timings["second server: last broadcast packet after its first packet"] = (max(late) - t2) if late else 0.0
        timings["second server: BROADCAST flag clear on the bus after"] = time.monotonic() - t2
        check(flags() & SEVERAL, f"SEVERAL flag ({flags():#x})")
        before = main_server.by_broadcast
        run_until(lambda: False, 3.0)
        check(main_server.by_broadcast == before, f"nothing broadcast while two servers are heard ({main_server.by_broadcast - before})")
        # The second server goes: after 10 s the fallback comes back for the server that needs it.
        second.close()
        second = None
        t3 = time.monotonic()
        check(run_until(lambda: flags() & BROADCAST, 14), "broadcast resumes 10 s after the second server is gone")
        timings["second server gone: broadcast resumed after"] = time.monotonic() - t3
        # The server goes away: lost.
        main_server.close()
        t4 = time.monotonic()
        check(wait_for(lambda: not lab.bus.helper()["provider_present"], timeout=8), "the server is lost when it stops")
        timings["lost after it stopped (silent 3 s here)"] = time.monotonic() - t4
        check(not flags() & (BROADCAST | ANSWERED), f"no broadcast and no answer with no server ({flags():#x})")
    finally:
        if second:
            second.close()
        lab.close()
    for name, seconds in timings.items():
        print(f"  timing: {name}: {seconds:.2f} s")


class Driver:
    """Steps SharedPortServer stand-ins on a thread of their own while a scenario waits on the bus."""

    def __init__(self, *servers):
        import threading
        self.servers = list(servers)
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        while not self.stop.is_set():
            now = time.monotonic()
            for s in list(self.servers):
                s.step(now)
            time.sleep(0.01)

    def close(self):
        self.stop.set()
        self.thread.join(timeout=2)
        for s in self.servers:
            s.close()


def helper_log(lab) -> list:
    import json
    try:
        with open(lab.log, encoding="utf-8") as f:
            return [json.loads(line) for line in f if line.strip()]
    except OSError:
        return []


def events(lab, name) -> list:
    return [e for e in helper_log(lab) if e.get("event") == name]


def scenario_mute_provider_gives_way(helper):
    """Round 6, problem 1 (owner's phone, 2026-11-27): the provider in use is heard but never answers (another program
    on its computer takes the unit's packets) while a second provider that would answer is heard. The mute one gives
    way after 15 s; the answering one keeps the place; when it leaves, the mute one is taken again (honestly shown as
    not answering); when the mute one starts answering, it is shown as answering. Never two shown the unit."""
    timings = {}
    lab = Lab(helper, "mute", silent_ms=3000, plain=True)   # B: an OverCue-type provider that answers (polls)
    lab.stop_provider()
    mute = SharedPortServer("127.0.0.2", lab.ports.control + 20, lab.helper_control, None)   # A: heard, never answers
    driver = Driver(mute)
    flags = lambda: lab.bus.helper()["provider_flags"]  # noqa: E731
    ip = lambda: lab.bus.helper()["provider_ip"] if lab.bus.helper()["provider_present"] else None  # noqa: E731
    try:
        check(wait_for(lambda: ip() == "127.0.0.2", timeout=4), "the mute provider is taken when it is the only one")
        t_a = time.monotonic()
        check(wait_for(lambda: flags() & NOT_ANSWERING, timeout=7), "and shown as not answering (red ring)")
        lab.bus.wish(0, generation=3, loaded=1, source=2, slot=3, key=31, ask=1)
        # Alone, it stays: with no other provider there is nothing to switch to.
        time.sleep(max(0.0, 16.5 - (time.monotonic() - t_a)))
        check(ip() == "127.0.0.2" and not events(lab, "switch"), "alone, the mute provider stays in use past 15 s")
        check(flags() & NOT_ANSWERING and not flags() & ANSWERED, f"still not answering, never white ({flags():#x})")
        # B appears. A has been mute for over 15 s already: the switch follows at once.
        lab.start_provider()
        t_b = time.monotonic()
        check(wait_for(lambda: ip() == LOOP, timeout=4), "the answering provider takes the place of the mute one")
        timings["mute for 16.5 s, then B heard: switch after"] = time.monotonic() - t_b
        check(wait_for(lambda: flags() & ANSWERED, timeout=3), "and is shown as answering (white dot) once it polled")
        check(wait_for(lambda: [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 31], timeout=4),
              "the deck's ask goes to the answering provider")
        switch = events(lab, "switch")
        check(len(switch) == 1 and switch[0]["from"] == "127.0.0.2" and switch[0]["to"] == LOOP, f"one switch, logged ({switch})")
        fixture = Fixture("5151515151515151", 4 * 32768, seed=51)
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 31, fixture.bank)
        fixture.publish(lab.provider, range(fixture.pages))
        check(wait_for(lambda: lab.state(0) == "COMPLETE", timeout=8), "and the deck gets its stems from it")
        # The one given up gets nothing more: no OVPC, no poll answers (stolen = what reached its port by unicast).
        time.sleep(0.5)
        before = mute.stolen
        time.sleep(3.0)
        check(mute.stolen == before, f"the mute provider gets nothing after the switch ({mute.stolen - before} packets)")
        check(ip() == LOOP and len(events(lab, "switch")) == 1, "no switch back while B answers")
        # B leaves: after the silence the mute one is taken again, shown as not answering, never white.
        lab.stop_provider()
        t_c = time.monotonic()
        check(wait_for(lambda: ip() == "127.0.0.2", timeout=8), "when the answering provider leaves, the mute one is taken again")
        timings["B gone: A taken again after"] = time.monotonic() - t_c
        check(wait_for(lambda: flags() & NOT_ANSWERING, timeout=7) and not flags() & ANSWERED,
              f"and shown as not answering ({flags():#x})")
        check(lab.state(0) == "COMPLETE", "what the deck has stays")
        # The mute one starts answering (the other program let go of the port): it is shown as answering.
        mute.answers = True
        t_d = time.monotonic()
        check(wait_for(lambda: flags() & ANSWERED and not flags() & NOT_ANSWERING, timeout=6),
              f"the mute provider that starts answering turns the dot white ({flags():#x})")
        timings["A starts answering: white after"] = time.monotonic() - t_d
        # A new ask now goes to it.
        lab.bus.wish(1, generation=4, loaded=1, source=2, slot=3, key=32, ask=1)
        check(wait_for(lambda: any(k == 0x06 for _t, k in mute.kinds) or mute.ovpc_at is not None, timeout=4), "it is in use")
    finally:
        driver.close()
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")
    for name, seconds in timings.items():
        print(f"  timing: {name}: {seconds:.2f} s")


def scenario_mute_switch_timing(helper):
    """The switch waits LS_MUTE_US (15 s) from the time the mute provider was taken; a second provider heard earlier
    does not make it sooner. Then the case the owner hit: the provider in use answered once (the phone), went away,
    the mute one was taken, and the phone comes back: it is taken within 15 s."""
    lab = Lab(helper, "mutet", silent_ms=3000, plain=True)
    lab.stop_provider()
    mute = SharedPortServer("127.0.0.2", lab.ports.control + 20, lab.helper_control, None)
    driver = Driver(mute)
    ip = lambda: lab.bus.helper()["provider_ip"] if lab.bus.helper()["provider_present"] else None  # noqa: E731
    try:
        check(wait_for(lambda: ip() == "127.0.0.2", timeout=4), "mute provider taken first")
        t_a = time.monotonic()
        lab.start_provider()   # B heard 0.5 s later
        check(wait_for(lambda: ip() == LOOP, timeout=20), "B taken")
        waited = time.monotonic() - t_a
        check(14.0 <= waited <= 16.5, f"after 15 s of no answer ({waited:.2f} s)")
        print(f"  timing: A taken, B heard: switch after {waited:.2f} s (bound 15 s)")
        lab.stop_provider()
        check(wait_for(lambda: ip() == "127.0.0.2", timeout=8), "B gone: A again")
        t_back = time.monotonic()
        lab.start_provider()   # the phone comes back
        check(wait_for(lambda: ip() == LOOP, timeout=20), "B back: taken again")
        print(f"  timing: B back while A in use: taken after {time.monotonic() - t_back:.2f} s")
    finally:
        driver.close()
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_both_answer_no_flapping(helper):
    """Two OverCue-type providers that both answer: the first in use stays, the second is never shown the unit."""
    lab = Lab(helper, "both", silent_ms=3000, plain=True)
    second = None
    try:
        check(wait_for(lambda: lab.bus.helper()["provider_present"] and lab.bus.helper()["provider_flags"] & ANSWERED, timeout=4),
              "first provider in use and answering")
        base = lab.ports.control + 30
        second = server.Provider("127.0.0.3", server.Ports(control=base, announce=0, portmap=base + 1, mount=base + 2, nfs=base + 3),
                                 name="Other Stems 2", plain_announce=True)
        for device in (1, 2):
            second.add_deck(LOOP, device, control_port=lab.helper_control, announce_port=lab.helper_control)
        second.start()
        lab.bus.wish(0, generation=5, loaded=1, source=2, slot=3, key=41, ask=1)
        time.sleep(20.0)
        h = lab.bus.helper()
        check(h["provider_ip"] == LOOP and not events(lab, "switch"), f"no switch in 20 s ({h['provider_ip']}, {events(lab, 'switch')})")
        check(second.decks[(LOOP, 1)].confirmations == 0 and second.stats.get("ovpc", 0) == 0,
              "the second provider gets no answers and no OVPC")
        check(lab.requests_of(proto.ACTION_ASK) and second.stats["requests"] == 0, "the ask went to the first only")
        check(h["provider_flags"] & ANSWERED and h["provider_flags"] & SEVERAL, f"white dot, several heard ({h['provider_flags']:#x})")
    finally:
        if second:
            second.close()
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_provider_restart_mid_transfer(helper):
    """A provider process restarts in the middle of a transfer (OverCue Desktop, 2026-11-27 10:14:56): its old job and
    handles are gone, it is back within a second. The deck asks again by itself and completes."""
    lab = Lab(helper, "restart", plain=True)   # OverCue-type: silence rule 30 s, far longer than the restart
    try:
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        fixture = Fixture("7171717171717171", 10 * 32768, seed=71)
        lab.bus.wish(0, generation=11, loaded=1, source=2, slot=3, key=71, ask=1)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK)), "asked")
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 71, fixture.bank)
        fixture.publish(lab.provider, range(0, 3))
        check(wait_for(lambda: lab.bus.session(0)["published"] == [3] * 4, timeout=6), "receiving, 3 pages")
        # The restart: the process goes, a new one comes up on the same ports with no jobs.
        lab.stop_provider()
        time.sleep(0.4)
        lab.requests.clear()
        lab.start_provider()
        t0 = time.monotonic()
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK), timeout=16), "the deck asks again by itself")
        asked_after = time.monotonic() - t0
        resume = events(lab, "resume")
        check(len(resume) >= 1 and resume[0]["why"] == "reads failing", f"logged as a resume ({resume})")
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 71, fixture.bank)
        fixture.publish(lab.provider, range(3, fixture.pages))
        check(wait_for(lambda: lab.state(0) == "COMPLETE", timeout=10), "and completes from the restarted provider")
        expect_page(lab, fixture, 0, 11, 1, 8, "after the restart")
        print(f"  timing: restart -> asked again after {asked_after:.2f} s; complete after {time.monotonic() - t0:.2f} s")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_stall_nudge_and_ask_again(helper):
    """A listing that stops gaining pages while its provider answers gets its request again (bounded); an ask refused
    is asked again by itself, twice, spaced, only while the deck holds the track."""
    lab = Lab(helper, "again", ask_limit=2, plain=True, extra_args=("--again-ms", "2000", "--nudge-ms", "2000"))
    try:
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        lab.bus.wish(0, generation=1, loaded=1, source=2, slot=3, key=81, ask=1)
        check(wait_for(lambda: lab.state(0) == "REFUSED", timeout=6), "an ask never listed is refused")
        t0 = time.monotonic()
        check(wait_for(lambda: events(lab, "ask_again"), timeout=5), "and asked again by itself")
        print(f"  timing: refused -> asked again after {time.monotonic() - t0:.2f} s (2 s in this test, 20 s on the unit)")
        check(wait_for(lambda: len(events(lab, "refused")) == 3, timeout=16), "refused again, twice")
        time.sleep(4.5)
        check(len(events(lab, "ask_again")) == 2 and lab.state(0) == "REFUSED", f"then it stays refused ({len(events(lab, 'ask_again'))} asks again)")
        # Asked again and listed: a refusal over by itself.
        lab.bus.wish(1, generation=2, loaded=1, source=2, slot=3, key=82, ask=1)
        check(wait_for(lambda: lab.state(1) == "REFUSED", timeout=6), "deck 2 refused")
        fixture = Fixture("8282828282828282", 6 * 32768, seed=82)
        lab.provider.list_track(lab.provider.decks[(LOOP, 1)], 2, 3, 82, fixture.bank)
        fixture.publish(lab.provider, range(0, 2))
        check(wait_for(lambda: lab.state(1) in ("LISTED", "RECEIVING"), timeout=8), "the next try is listed")
        # Its pages stop coming: the request goes again, at most 6 times.
        t1 = time.monotonic()
        check(wait_for(lambda: events(lab, "nudge"), timeout=6), "a stalled listing is nudged")
        print(f"  timing: last page -> nudge after {time.monotonic() - t1:.2f} s (2 s in this test, 30 s on the unit)")
        fixture.publish(lab.provider, range(2, fixture.pages))
        check(wait_for(lambda: lab.state(1) == "COMPLETE", timeout=8), "and completes when pages come again")
        # A refused deck that changed track is not asked again for the old one.
        lab.bus.wish(0, generation=9, loaded=1, source=2, slot=3, key=83, ask=1)
        check(wait_for(lambda: lab.state(0) == "REFUSED" and lab.bus.session(0)["key"] == 83, timeout=8), "new track refused")
        lab.bus.wish(0, generation=10, loaded=0, key=0, ask=0)
        n = len(events(lab, "ask_again"))
        time.sleep(3.0)
        check(len(events(lab, "ask_again")) == n, "a deck that let go of the track is not asked again")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_stick_busy_waits(helper):
    """Round 6: while the player says a track loads (wish.stick_busy), a deck's first ask waits and its track is not
    shown in poll answers; when the load is over the ask goes out. An ask already out is not held back."""
    lab = Lab(helper, "stick", plain=True)
    try:
        check(wait_for(lambda: lab.state(0) == "IDLE"), "idle")
        lab.bus.wish(0, generation=3, loaded=1, source=2, slot=3, key=91, ask=1, stick_busy=1)
        time.sleep(2.5)
        deck = lab.provider.decks[(LOOP, 1)]
        shown = deck.confirmed.key if deck.confirmed else None
        check(not lab.requests_of(proto.ACTION_ASK) and lab.state(0) == "ASKED", f"no ask while a track loads ({len(lab.requests_of(proto.ACTION_ASK))})")
        check(shown in (0, None), f"and the track is not shown in poll answers (key {shown})")
        check(events(lab, "stick_wait"), "logged as stick_wait")
        lab.bus.wish(0, generation=3, loaded=1, source=2, slot=3, key=91, ask=1, stick_busy=0)
        check(wait_for(lambda: lab.requests_of(proto.ACTION_ASK), timeout=3), "the ask goes out once the load is over")
        check(events(lab, "stick_quiet"), "logged as stick_quiet")
        n = len(lab.requests_of(proto.ACTION_ASK))
        lab.bus.wish(0, generation=3, loaded=1, source=2, slot=3, key=91, ask=1, stick_busy=1)
        check(wait_for(lambda: len(lab.requests_of(proto.ACTION_ASK)) > n, timeout=3), "an ask already out goes on during a later load")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def scenario_cache_reload_while_held(helper):
    """OverCue-type provider: a track already cached on the provider (either still in CDJMODS/index.json from an
    earlier session, or unlisted from index.json while its bundle stays on NFS and remembered in the helper's LRU)
    binds and pulls immediately even while the other deck holds the provider's turn generating an uncached track,
    sending zero competing asks. An evicted LRU bundle drops cleanly and waits its turn without failing; a provider
    loss clears the LRU."""
    lab = Lab(helper, "cachereload", plain=True, ask_limit=3, silent_ms=1500)
    retained = {}
    try:
        orig_bank = lab.provider._bank
        lab.provider._bank = lambda bundle: orig_bank(bundle) or retained.get(bundle)
        check(wait_for(lambda: lab.state(0) == "IDLE" and lab.state(1) == "IDLE"), "both decks idle")
        deck1 = lab.provider.decks[(LOOP, 1)]
        deck2 = lab.provider.decks[(LOOP, 2)]

        # 1. Track A completes on deck 2 (populates helper LRU), then deck 2 unloads.
        track_a = Fixture("a1a1a1a1a1a1a1a1", 6 * 32768, seed=11)
        lab.bus.wish(1, generation=10, loaded=1, source=2, slot=3, key=201, ask=1)
        check(wait_for(lambda: [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 201]), "deck 2 asks for track A")
        lab.provider.list_track(deck2, 2, 3, 201, track_a.bank)
        track_a.publish(lab.provider, range(track_a.pages))
        check(wait_for(lambda: lab.state(1) == "COMPLETE"), "deck 2 completes track A")
        expect_page(lab, track_a, 1, 10, 0, 0, "track A initial")
        lab.bus.wish(1, generation=11, loaded=0)
        check(wait_for(lambda: lab.state(1) == "IDLE"), "deck 2 unloaded")

        # 2. Deck 1 starts an uncached track B (holds overcue_turn while ASKED, then LISTED with 0 pages).
        track_b = Fixture("b2b2b2b2b2b2b2b2", 8 * 32768, seed=12)
        lab.requests.clear()
        lab.bus.wish(0, generation=12, loaded=1, source=1, slot=3, key=101, ask=1)
        check(wait_for(lambda: [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 101]), "deck 1 asks for uncached track B")
        check(lab.state(0) == "ASKED", "deck 1 is ASKED (holding overcue_turn)")

        # 3. Pre-cached track C is already in index.json (never seen by this helper, so NOT in LRU).
        # Reloading it on deck 2 while deck 1 is ASKED must bind via index.json with zero asks and zero hold.
        track_c = Fixture("c3c3c3c3c3c3c3c3", 5 * 32768, seed=13)
        track_c.publish(lab.provider, range(track_c.pages))
        lab.provider.list_track(deck2, 2, 3, 203, track_c.bank)
        lab.bus.wish(1, generation=13, loaded=1, source=2, slot=3, key=203, ask=1)
        check(wait_for(lambda: lab.state(1) == "COMPLETE", timeout=4), "pre-cached track C binds immediately from index.json while deck 1 generates")
        check(not [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 203], "zero competing ASK for index.json cache hit")
        check(not [e for e in events(lab, "held") if e.get("deck") == 2], "zero held events for index.json cache hit")
        check(any(e.get("deck") == 2 and e.get("via") == "index" for e in events(lab, "cache_hit")), "logged cache_hit from index")
        expect_page(lab, track_c, 1, 13, 2, 4, "track C index hit")

        # 4. Unlist track A from index.json while keeping its bundle readable on NFS (as OverCue Desktop does after ~30 s).
        # Also move deck 1 to LISTED (0 pages published) — still holds overcue_turn.
        lab.provider.list_track(deck1, 1, 3, 101, track_b.bank)
        check(wait_for(lambda: lab.state(0) == "LISTED"), "deck 1 is LISTED with 0 pages")
        retained[track_a.bundle] = track_a.bank
        lab.provider.unlist(LOOP, 2)
        lab.bus.wish(1, generation=14, loaded=0)
        check(wait_for(lambda: lab.state(1) == "IDLE"), "deck 2 unloaded before LRU test")
        lab.bus.wish(1, generation=15, loaded=1, source=2, slot=3, key=201, ask=1)
        check(wait_for(lambda: lab.state(1) == "COMPLETE", timeout=4), "unlisted track A binds immediately from helper LRU while deck 1 is LISTED")
        check(not [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 201], "zero competing ASK for LRU cache hit")
        check(not [e for e in events(lab, "held") if e.get("deck") == 2], "zero held events for LRU cache hit")
        check(any(e.get("deck") == 2 and e.get("via") == "lru" for e in events(lab, "cache_hit")), "logged cache_hit from lru")
        expect_page(lab, track_a, 1, 15, 1, 3, "track A LRU hit")

        # 4b. Cross-deck local-player LRU hit: track A was completed with source=2, slot=3; reloading it with
        # source=1, slot=3 (the same physical USB 2 stick on deck 1) must still hit the LRU immediately, while
        # a remote Pro DJ Link player (source=3, slot=3) must NOT falsely match.
        lab.bus.wish(1, generation=151, loaded=0)
        check(wait_for(lambda: lab.state(1) == "IDLE"), "deck 2 unloaded before cross-deck LRU test")
        hits_before = len(events(lab, "cache_hit"))
        lab.bus.wish(1, generation=152, loaded=1, source=1, slot=3, key=201, ask=1)
        check(wait_for(lambda: lab.state(1) == "COMPLETE", timeout=4), "local source=1 hits LRU populated by source=2")
        check(len(events(lab, "cache_hit")) > hits_before, "cross-deck local LRU logged cache_hit")
        lab.bus.wish(1, generation=153, loaded=0)
        check(wait_for(lambda: lab.state(1) == "IDLE"), "deck 2 unloaded before remote-source isolation test")
        lab.bus.wish(1, generation=154, loaded=1, source=3, slot=3, key=201, ask=1)
        time.sleep(1.0)
        check(lab.state(1) == "ASKED", f"remote source=3 does not match local LRU ({lab.state(1)})")
        check(not [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 201], "remote source=3 still obeys overcue_turn")

        # 5. Evict track A from NFS (neither in index.json nor on NFS). Reloading on deck 2 must drop stale LRU
        # cleanly and wait behind deck 1 without entering ERROR, then ask once deck 1 completes.
        lab.bus.wish(1, generation=16, loaded=0)
        check(wait_for(lambda: lab.state(1) == "IDLE"), "deck 2 unloaded before eviction test")
        retained.pop(track_a.bundle, None)
        lab.bus.wish(1, generation=17, loaded=1, source=2, slot=3, key=201, ask=1)
        time.sleep(1.3)
        check(lab.state(1) == "ASKED", f"evicted LRU waits as ASKED, not ERROR ({lab.state(1)})")
        check(not [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 201], "evicted track still obeys overcue_turn")
        check(any(e.get("deck") == 2 for e in events(lab, "held")), "evicted track logs held while deck 1 finishes")
        # Complete deck 1's track B -> deck 2 now gets its turn and asks.
        track_b.publish(lab.provider, range(track_b.pages))
        check(wait_for(lambda: lab.state(0) == "COMPLETE"), "deck 1 completes track B")
        check(wait_for(lambda: [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 201], timeout=4),
              "deck 2 asks for evicted track once deck 1 completes")
        lab.provider.list_track(deck2, 2, 3, 201, track_a.bank)
        check(wait_for(lambda: lab.state(1) == "COMPLETE", timeout=4), "deck 2 completes after re-ask")

        # 6. Provider loss clears the LRU: when provider restarts without listing track A, deck 2 must ASK.
        lab.bus.wish(1, generation=18, loaded=0)
        check(wait_for(lambda: lab.state(1) == "IDLE"), "deck 2 unloaded before provider loss")
        lab.stop_provider()
        check(wait_for(lambda: not lab.bus.helper()["provider_present"], timeout=6), "provider lost")
        lab.requests.clear()
        lab.start_provider()
        orig_bank2 = lab.provider._bank
        retained[track_a.bundle] = track_a.bank  # even if same bundle name existed on NFS, LRU must have been cleared
        lab.provider._bank = lambda bundle: orig_bank2(bundle) or retained.get(bundle)
        check(wait_for(lambda: lab.bus.helper()["provider_present"] and lab.state(1) == "IDLE", timeout=6), "provider returned")
        lab.bus.wish(1, generation=19, loaded=1, source=2, slot=3, key=201, ask=1)
        check(wait_for(lambda: [r for r in lab.requests_of(proto.ACTION_ASK) if r.key == 201], timeout=4),
              "provider loss cleared LRU so deck 2 asks instead of using stale LRU")
    finally:
        code, stderr = lab.close()
        check(code in (0, -15), f"the helper exits cleanly (code {code}) {stderr[-400:]}")


def main() -> int:
    helper = os.path.abspath(sys.argv[1])
    scenarios = (scenario_main, scenario_two_decks_and_order, scenario_refused_and_retry, scenario_server_queue_status, scenario_provider_lost, scenario_lossy_reads, scenario_big_reads, scenario_second_job, scenario_lifetime,
                 scenario_two_providers_one_address, scenario_greedy_provider, scenario_connected_sign_and_broadcast,
                 scenario_mute_provider_gives_way, scenario_mute_switch_timing, scenario_both_answer_no_flapping,
                 scenario_provider_restart_mid_transfer, scenario_stall_nudge_and_ask_again, scenario_stick_busy_waits,
                 scenario_cache_reload_while_held)
    if "--tap" in sys.argv[2:]:
        if not tap_allowed():
            print("SKIP: the packet tap needs CAP_NET_RAW (run as root)")
            return 0
        scenarios = (scenario_tap,)
    only = [a.split("=", 1)[1].split(",") for a in sys.argv[2:] if a.startswith("--only=")]
    if only:
        scenarios = tuple(s for s in scenarios if s.__name__ in only[0] or s.__name__.replace("scenario_", "") in only[0])
    for scenario in scenarios:
        before = failures
        started = time.monotonic()
        scenario(helper)
        print(f"{scenario.__name__}: {'ok' if failures == before else 'FAILED'} ({time.monotonic() - started:.1f} s)")
    print(f"{'FAIL' if failures else 'PASS'}: {checks} checks, {failures} failed")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
