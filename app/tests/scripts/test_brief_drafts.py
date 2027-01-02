#!/usr/bin/env python3
"""Brief drafts: review, correct, schedule and publish — and what must never
be published.

Runs against a throwaway data folder and a throwaway git "origin" (a bare
site repository with a finterm/ folder), so publish() really commits and pushes, without
touching the real site or the real worktree. No network.
"""

import json
import os
import shutil
import subprocess
import sys
import types
import tempfile
from datetime import date, datetime, timedelta, timezone
from pathlib import Path

TMP = tempfile.mkdtemp(prefix="brief-drafts-test-")
os.environ["FINTERM_DATA_DIR"] = TMP
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))
import brief_drafts as bd  # noqa: E402
import weekly_brief_core as wb  # noqa: E402

FAILURES = []
POST = "site/_posts/2026-11-09-insider-buying.md"
URL = "https://hanlexon.github.io/finterm/brief/2026-11-09/"


def git(*args, cwd):
    subprocess.run(["git", *args], cwd=cwd, check=True, capture_output=True)


def origin():
    """A bare origin with an initial site, cloned as the publishing worktree."""
    bare = Path(TMP) / "origin.git"
    if bare.exists():
        return bare
    git("init", "--quiet", "--bare", "-b", "main", str(bare), cwd=TMP)
    seed = Path(TMP) / "seed"
    (seed / "finterm/_posts").mkdir(parents=True)
    (seed / "finterm/index.md").write_text("home\n")
    (seed / "finterm/_config.yml").write_text("title: t\n")
    git("init", "--quiet", "-b", "main", cwd=seed)
    for k, v in (("user.email", "t@example.com"), ("user.name", "t")):
        git("config", k, v, cwd=seed)
    git("add", "-A", cwd=seed)
    git("commit", "--quiet", "-m", "seed", cwd=seed)
    git("remote", "add", "origin", str(bare), cwd=seed)
    git("push", "--quiet", "origin", "main", cwd=seed)
    wt = bd.worktree()
    git("clone", "--quiet", str(bare), str(wt), cwd=TMP)
    for k, v in (("user.email", "t@example.com"), ("user.name", "t")):
        git("config", k, v, cwd=wt)
    return bare


def body(private=True):
    lines = ["## Markets and economy", "", "| 10-year Treasury | 4.92% |", "",
             "## Stocks", "",
             "| Insider buying | Company |", "|---|---|", "| AAA | Alpha |", "",
             "## Week ahead, Nov 16–20", "", "| Wed 18 | 8:30 CPI |", ""]
    if private:
        lines += wb.private_block(["## Private: IPOs ahead (Nasdaq calendar — only you see this; never published)",
                                   "", "| 2026-11-19 | SECRETCO | Secret Co |"])
    return lines


def make_weekly(did="weekly-2026-w46", complete=True):
    stamp = "<!-- issue 2026-W46 stamp 20261114T000000Z -->"
    post = wb.page({"title": "Weekly brief", "date": date(2026, 11, 9)},
                   [stamp, "", "{% raw %}"] + body() + ["{% endraw %}", ""], wb.ISSUE_DISCLAIMER)
    ever = wb.page({"title": "Insider", "permalink": "/insider-cluster-buys/"},
                   ["_Updated November 14, 2026 · links_", "", stamp, "", "{% raw %}",
                    "## Insider buying clusters", "", "| AAA | Alpha |", "{% endraw %}", ""])
    issue = {"issue": "2026-W46", "url": URL, "stamp": "20261114T000000Z", "x": f"Insider buying. {URL}",
             "complete": complete, "notes": [] if complete else ["3 of 5 days read"]}
    m = {"id": did, "kind": "weekly", "title": "Weekly brief 2026-W46", "key": "2026-W46", "url": URL,
         "main": POST, "files": [POST] + list(bd.WEEKLY_FILES), "state": "ready", "edited": False,
         "complete": complete, "notes": issue["notes"], "created": bd._iso(bd._now()),
         "x_text": issue["x"], "x_generated": issue["x"]}
    for which in ("files", "generated"):
        for rel, text in ((POST, post), ("site/insider-cluster-buys.md", ever),
                          ("site/issue.json", json.dumps(issue)), ("site/_data/announce.json", json.dumps(issue))):
            p = bd._file(m, rel, which)
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(text, encoding="utf-8")
    bd.store(m)
    return m


# ── format ───────────────────────────────────────────────────────────────────

def test_split_join_round_trip_keeps_stamp_and_disclaimer():
    m = make_weekly("weekly-rt")
    text = bd._file(m, POST).read_text(encoding="utf-8")
    front, stamp, b, disc = bd.split_page(text)
    assert stamp.startswith("<!-- issue 2026-W46 stamp") and disc == f"_{wb.ISSUE_DISCLAIMER}_"
    assert "{% raw %}" not in "\n".join(b)
    again = bd.split_page(bd.join_page(front, stamp, b, disc))
    assert again == (front, stamp, b, disc)


def test_strip_private_fails_closed():
    text = "a\n<!-- private -->\nsecret\n<!-- /private -->\nb\n<!-- private -->\nunclosed secret\nmore"
    out = wb.strip_private(text)
    assert out == "a\nb", out
    assert "secret" not in out


def test_check_body():
    m = {"kind": "weekly"}
    assert "empty" in bd.check_body(m, "  ")
    assert "endraw" in bd.check_body(m, "## Insider buying clusters\n{% endraw %}")
    assert bd.check_body(m, "## Something else") is None  # no heading is needed: sections are the owner's choice
    assert "private" in bd.check_body(m, "## Insider buying clusters\n<!-- private -->\nx")
    assert bd.check_body({"kind": "theme"}, "## The theme\ntext") is None


# ── edit ─────────────────────────────────────────────────────────────────────

def test_save_marks_edited_restamps_and_evergreen_stays_generated():
    m = make_weekly("weekly-save")
    got = bd.get(m["id"])
    edited = got["body"].replace("| AAA | Alpha |", "| AAA | Alpha Corp (corrected) |")
    r = bd.save(m["id"], body=edited)
    assert not r.get("error") and r["edited"], r
    post = bd._file(m, POST).read_text(encoding="utf-8")
    ever = bd._file(m, "site/insider-cluster-buys.md").read_text(encoding="utf-8")
    assert "Alpha Corp (corrected)" in post and "| AAA | Alpha |" in ever  # the full list is not the issue's table
    assert "_Updated November 14, 2026" in ever and "SECRETCO" not in ever
    stamp = bd.split_page(post)[1]
    assert stamp != "<!-- issue 2026-W46 stamp 20261114T000000Z -->"
    issue = json.loads(bd._file(m, "site/issue.json").read_text())
    assert stamp.endswith(f"stamp {issue['stamp']} -->"), (stamp, issue["stamp"])
    # back to the generated text: not edited any more — the evergreen too, should
    # it carry a correction from before it was separate
    bd._file(m, "site/insider-cluster-buys.md").write_text(ever.replace("Alpha", "Old correction"))
    r = bd.revert(m["id"])
    assert not r.get("error") and not r["edited"], r
    assert "Old correction" not in bd._file(m, "site/insider-cluster-buys.md").read_text()


def test_x_text_must_keep_the_link_and_lands_in_issue_json():
    m = make_weekly("weekly-x")
    assert "link" in bd.save(m["id"], x_text="no link here")["error"]
    r = bd.save(m["id"], x_text=f"Corrected post {URL}", post_x=True)
    assert not r.get("error") and r["post_x"], r
    assert json.loads(bd._file(m, "site/issue.json").read_text())["x"] == f"Corrected post {URL}"


# ── schedule and publish ─────────────────────────────────────────────────────

def test_schedule_rules():
    m = make_weekly("weekly-sched", complete=False)
    past = (datetime.now(timezone.utc) - timedelta(hours=1)).isoformat()
    assert "passed" in bd.schedule(m["id"], past)["error"]
    soon = (datetime.now(timezone.utc) + timedelta(hours=1)).isoformat()
    assert bd.schedule(m["id"], soon).get("needs_confirm")  # an incomplete week asks first
    r = bd.schedule(m["id"], soon, accept_incomplete=True)
    assert r["schedule_at"] and r["accept_incomplete"], r
    assert bd.schedule(m["id"], "")["schedule_at"] == ""


def test_publish_pushes_public_files_only():
    bare = origin()
    m = make_weekly("weekly-pub", complete=False)
    assert bd.publish(m["id"]).get("needs_confirm")  # incomplete: confirm first
    r = bd.publish(m["id"], accept_incomplete=True)
    assert not r.get("error") and r["state"] == "published", r
    shown = subprocess.run(["git", "--git-dir", str(bare), "show", f"main:{bd._in_site(POST)}"], capture_output=True,
                           text=True).stdout
    assert "| Insider buying |" in shown and "## Week ahead" in shown
    assert "SECRETCO" not in shown and "private" not in shown, "a private section was published"
    # published drafts are frozen
    assert "already published" in bd.save(m["id"], body="## Insider buying clusters\nx")["error"]
    # the worktree is left clean at origin/main
    st = subprocess.run(["git", "-C", str(bd.worktree()), "status", "--porcelain"], capture_output=True, text=True)
    assert st.stdout.strip() == "", st.stdout


def test_only_a_published_brief_is_compared_with():
    origin()
    wb = bd.wb
    assert str(wb.lists_path()).startswith(str(TMP)), wb.lists_path()  # never the owner's
    m = make_weekly("weekly-lists")
    m["key"] = "2026-W70"
    bd.store(m)
    bd.lists_file(m["id"]).write_text(json.dumps({"quarter": "2026-09-30"}))
    assert "2026-W70" not in wb.read_lists()  # a draft is nothing to compare with
    assert bd.publish(m["id"], accept_incomplete=True)["state"] == "published"
    assert wb.read_lists()["2026-W70"] == {"quarter": "2026-09-30"}
    # a record that cannot be written never fails a publish
    real, wb.keep_lists = wb.keep_lists, lambda *a: (_ for _ in ()).throw(PermissionError("no"))
    try:
        bd._keep_lists(m)
    finally:
        wb.keep_lists = real


def test_publish_refuses_personal_data():
    bare = origin()
    head = lambda: subprocess.run(["git", "--git-dir", str(bare), "rev-parse", "main"], capture_output=True,
                                  text=True).stdout
    before = head()
    m = make_weekly("weekly-personal")
    f = bd._file(m, POST)
    f.write_text(f.read_text().replace("## Week ahead", f"{os.path.expanduser('~')}/notes.txt\n\n## Week ahead"))
    r = bd.publish(m["id"], accept_incomplete=True)
    assert "personal data" in r.get("error", ""), r
    assert head() == before, "a brief with personal data was pushed"
    assert bd.load(m["id"])["state"] == "ready"
    st = subprocess.run(["git", "-C", str(bd.worktree()), "status", "--porcelain"], capture_output=True, text=True)
    assert st.stdout.strip() == "", st.stdout


def test_tick_publishes_what_is_due():
    origin()
    m = make_weekly("weekly-tick")
    m["schedule_at"] = (datetime.now(timezone.utc) - timedelta(minutes=1)).isoformat()
    bd.store(m)
    m2 = make_weekly("weekly-later")
    m2["schedule_at"] = (datetime.now(timezone.utc) + timedelta(days=1)).isoformat()
    bd.store(m2)
    out = bd.tick(log=lambda *_: None)
    assert "weekly-tick" in out["acted"] and "weekly-later" not in out["acted"], out
    assert bd.load("weekly-tick")["state"] == "published" and bd.load("weekly-later")["state"] == "ready"


def test_the_weekly_run_is_off_until_turned_on_and_runs_once_at_its_time():
    d = lambda *a: datetime(*a)
    mon = d(2031, 11, 24, 10)  # a Monday
    started = []
    go = lambda: started.append(1)
    bd.settings_set(bd.DEFAULT_SETTINGS)
    assert not bd.auto_run_due(mon) and not bd.auto_run(mon, start=go) and not started  # off: never
    # turned on on Monday, for Sundays at 09:00: yesterday's time is NOT run for ticking the box
    bd.settings_set({"auto": "draft"})
    assert bd._auto_mark() == bd.auto_moment(bd.settings_get()).isoformat()
    # the owner's own time: Tuesday 14:30
    out = bd.settings_set({"day": "tue", "time": "14:30"})
    assert (out["day"], out["time"]) == ("tue", "14:30"), out
    s = bd.settings_get()
    assert bd.auto_moment(s, d(2031, 11, 25, 14, 29)) == d(2031, 11, 18, 14, 30)  # not yet today: last week's
    assert bd.auto_moment(s, d(2031, 11, 25, 14, 30)) == d(2031, 11, 25, 14, 30)
    bd._auto_mark(d(2031, 11, 18, 14, 30))  # (last week's was acted on)
    assert not bd.auto_run(d(2031, 11, 25, 14, 29), start=go) and not started
    assert bd.auto_run(d(2031, 11, 25, 14, 31), start=go) and started == [1]  # its time has come: once
    assert not bd.auto_run(d(2031, 11, 25, 14, 41), start=go) and started == [1]  # the next tick: not again
    # the computer was off: caught up while it is still that issue's week (a
    # Tuesday run: Wednesday yes, Thursday would file it under the next week)
    bd._auto_mark(d(2031, 11, 18, 14, 30))
    assert bd.auto_run_due(d(2031, 11, 26, 14, 0)) and not bd.auto_run_due(d(2031, 11, 27, 9, 0))
    # draft to publish moves nothing: the run still owed stays owed
    bd.settings_set({"auto": "publish"})
    assert bd.auto_run_due(d(2031, 11, 26, 14, 0)) and bd.settings_get()["auto_last"] == "publish"
    # a start that fails is not recorded as done: the next tick tries again
    def broken():
        raise OSError("no such file")
    try:
        bd.auto_run(d(2031, 11, 26, 14, 0), start=broken)
    except OSError:
        pass
    assert bd.auto_run_due(d(2031, 11, 26, 14, 10))
    # a settings file with a number for the time does not break reading it
    assert bd._clock(900) is None and "error" in bd.settings_set({"time": 930})
    bd.settings_set({"auto": "off"})
    assert not bd.auto_run_due(d(2031, 11, 25, 14, 31))
    bd.settings_set(bd.DEFAULT_SETTINGS)


def test_settings_validate_and_drive_the_build():
    st = bd.settings_get()
    assert st["detail"] == "standard" and st["auto"] == "off" and "insider" in st["topics"], st
    assert (st["day"], st["time"]) == ("sun", "09:00"), st
    assert "error" in bd.settings_set({"day": "someday"}) and "error" in bd.settings_set({"time": "25:00"})
    assert "error" in bd.settings_set({"topics": ["nope"]})
    assert "error" in bd.settings_set({"topics": ["summary"]})  # nothing of its own: refused
    assert bd.settings_set({"v": 4, "topics": ["ipo_private"]})["topics"] == ["ipo_priced", "ipo_ahead", "lockups"]  # its name before it was public
    bd.settings_set(bd.DEFAULT_SETTINGS)
    assert "error" in bd.settings_set({"platforms": ["myspace"]})
    assert "error" in bd.settings_set({"detail": "huge"})
    out = bd.settings_set({"v": 5, "topics": ["funds", "macro", "summary"], "detail": "short", "platforms": ["mastodon", "x"],
                           "auto": "publish"})
    assert out["topics"] == ["summary", "macro", "funds"] and out["platforms"] == ["x", "mastodon"], out  # canonical order
    assert bd.settings_get() == out
    bd.settings_set(bd.DEFAULT_SETTINGS)


def test_post_to_replaces_post_x_and_older_drafts_still_read():
    m = make_weekly("weekly-platforms")
    assert bd.post_to(m) == []
    m["post_x"] = True  # a draft from before platforms
    bd.store(m)
    assert bd.post_to(bd.load("weekly-platforms")) == ["x"]
    out = bd.save("weekly-platforms", post_to_list=["x", "bluesky"])
    assert out.get("post_to") == ["x", "bluesky"], out
    assert "error" in bd.save("weekly-platforms", post_to_list=["myspace"])
    # The per-network texts: X's is the edited one, the others the issue's own.
    texts = bd._texts(bd.load("weekly-platforms"))
    assert texts["x"].endswith(URL), texts


def test_settings_from_before_the_one_page_brief():
    bd.settings_path().parent.mkdir(parents=True, exist_ok=True)
    bd.settings_path().write_text(json.dumps({"topics": ["summary", "insider", "screens"], "detail": "short"}))
    st = bd.settings_get()
    assert st["topics"] == ["summary", "earnings", "insider", "funds", "screens", "mine"] and st["detail"] == "short" and st["v"] == 5, st
    # A screen without a box for fund moves does not switch them off...
    assert "funds" in bd.settings_set({"topics": ["insider", "screens"], "detail": "full"})["topics"]
    # ...nor, of before, the IPOs, which it knows by another name
    bd.settings_set({"v": 4, "topics": ["ipo", "insider", "funds"]})
    assert bd.settings_set({"v": 2, "topics": ["insider"], "detail": "full"})["topics"] == ["ipo_priced", "ipo_ahead", "lockups", "insider"]
    # a v4 screen still running finds no box for them and sends none: kept
    assert bd.settings_set({"v": 4, "topics": ["insider", "funds"]})["topics"][:3] == ["ipo_priced", "ipo_ahead", "lockups"]
    # a v5 screen has a box for each IPO table: one off stays off
    assert bd.settings_set({"v": 5, "topics": ["ipo_priced", "lockups", "insider"]})["topics"] == \
        ["ipo_priced", "lockups", "insider"]
    # ...one with a box does, for good.
    bd.settings_set({"v": 5, "topics": ["summary", "insider", "screens"]})
    assert bd.settings_get()["topics"] == ["summary", "insider", "screens"], bd.settings_get()
    assert "error" in bd.settings_set({"topics": ["summary"]})
    bd.settings_path().write_text("[1]")  # not a settings file: the defaults
    assert bd.settings_get()["topics"] == list(bd.TOPICS)
    bd.settings_set(bd.DEFAULT_SETTINGS)


def test_platforms_chosen_on_a_draft_survive_a_rebuild_settings_drive_the_rest():
    m = make_weekly("weekly-chosen")
    assert not bd.post_to_chosen(m)
    bd.save("weekly-chosen", post_to_list=["x"])
    assert bd.post_to_chosen(bd.load("weekly-chosen"))
    old = {"id": "o", "post_x": False}  # a draft from before platforms: its choice stands
    assert bd.post_to_chosen(old) and bd.post_to(old) == []


def test_a_corrected_text_goes_everywhere():
    m = make_weekly("weekly-corrected")
    t = bd._texts(m)
    assert t["x"] == m["x_text"]
    bd.save("weekly-corrected", x_text="Corrected figure. " + URL)
    t = bd._texts(bd.load("weekly-corrected"))
    assert t["x"] == t["bluesky"] == t["mastodon"] == "Corrected figure. " + URL, t


def test_not_connected_is_skipped_and_old_x_error_kept():
    import social_post as sp
    m = make_weekly("weekly-skip")
    m.update({"post_to": ["x", "bluesky"], "key": "2026-W99"})
    saved = dict(sp._configured)
    sp._configured.update({"x": True, "bluesky": False})
    try:
        assert bd.pending_posts(m) == ["x"], bd.pending_posts(m)
        assert bd._not_connected(["x", "bluesky"]) == ["bluesky"]
    finally:
        sp._configured.clear()
        sp._configured.update(saved)
    assert bd.post_errors({"x_error": "failed: 403"}) == {"x": "failed: 403"}
    assert bd.post_errors({"x_error": "old", "x_ref": "123"}) == {}


def test_post_now_needs_a_published_brief():
    make_weekly("weekly-not-yet")
    assert "Publish the brief first" in bd.post_now("weekly-not-yet", ["x"]).get("error", "")


class FakeNetworks:
    """Posting without a network: what was sent, and with which arguments."""

    def __init__(self):
        self.sent = []

    def post(self, name):
        def go(text, creds, issue, **kw):
            self.sent.append((name, text, kw))
            return f"{name}-{len(self.sent)}"
        return go

    def __enter__(self):
        import social_post as sp
        self.saved = (sp.NETWORKS, sp.credentials, dict(sp._configured), bd.page_live)
        sp.NETWORKS = [("x", (), self.post("x")), ("bluesky", (), self.post("bluesky"))]
        sp.credentials = lambda keys: {}
        sp._configured.update({"x": True, "bluesky": True})
        self.live = True
        bd.page_live = lambda m: self.live
        return self

    def __exit__(self, *a):
        import social_post as sp
        sp.NETWORKS, sp.credentials, conf, bd.page_live = self.saved
        sp._configured.clear()
        sp._configured.update(conf)


def test_post_on_demand_publishes_first_and_again_only_when_asked():
    origin()
    with FakeNetworks() as net:
        m = make_weekly("weekly-demand")
        m["key"] = "2026-W77"
        bd.store(m)
        assert "Tick a platform" in bd.post_now("weekly-demand", [], publish_first=True)["error"]
        net.live = False  # published, the page not up yet: posted by the next tick
        m["post_to"] = ["x", "bluesky"]  # an earlier choice: only what was asked for goes out
        bd.store(m)
        r = bd.post_now("weekly-demand", ["x"], publish_first=True)
        assert r["state"] == "published" and r["waiting"] and "as soon as it is" in r["error"] and not net.sent, r
        assert bd.load("weekly-demand")["post_to"] == ["x"]
        net.live = True
        bd.tick(log=lambda *_: None)
        assert [s[0] for s in net.sent] == ["x"], net.sent
        bd.tick(log=lambda *_: None)
        bd.post_now("weekly-demand", ["x"])  # already there, not asked for again
        assert len(net.sent) == 1, net.sent
        # a repeat is never left for a tick: not live, nothing is kept
        net.live = False
        r = bd.post_now("weekly-demand", ["x"], again=True)
        assert r["waiting"] and "post again once it is" in r["error"], r
        net.live = True
        bd.tick(log=lambda *_: None)
        assert len(net.sent) == 1, net.sent
        # ...nor by a tick that runs while it is being sent
        real = net.post("x")
        import social_post as sp

        def slow(text, creds, issue, **kw):
            # what a tick would send meanwhile: never the repeat
            assert "x" not in bd.pending_posts(bd.load("weekly-demand"))
            return real(text, creds, issue, **kw)
        sp.NETWORKS[0] = ("x", (), slow)
        r = bd.post_now("weekly-demand", ["x", "bluesky"], again=True)
        sp.NETWORKS[0] = ("x", (), real)
        # (Bluesky had not had it: an ordinary post, whoever sends it first)
        assert sorted(s[0] for s in net.sent) == ["bluesky", "x", "x"], net.sent
        again = [s for s in net.sent if s[0] == "x"][1]
        assert again[2] == {"trust_duplicate": False}, net.sent  # X's duplicate refusal is then a failure
        assert r["posted"]["x"] != "x-1", r
        bd.tick(log=lambda *_: None)
        assert len(net.sent) == 3
        bd.post_now("weekly-demand", ["bluesky"], again=True)
        assert net.sent[3][2] == {"again": True}, net.sent
        sp._configured["bluesky"] = False
        assert "Not connected: bluesky" in bd.post_now("weekly-demand", ["bluesky"], again=True)["error"]
        assert bd.post_now("weekly-demand", ["x", "bluesky"])["off"] == ["bluesky"]
        # an earlier failure of another platform is not this call's answer
        sp._configured["bluesky"] = True
        late = bd.load("weekly-demand")
        late["post_errors"] = {"x": "failed: 403"}
        bd.store(late)
        assert bd.post_now("weekly-demand", ["bluesky"], again=True)["post_errors"] == {}
        # a new edition: published, its page waited for, then posted again
        late = bd.load("weekly-demand")
        late.update({"state": "ready"})
        bd.store(late)
        sleep, seen = bd.time.sleep, []
        net.live = False
        bd.time.sleep = lambda s: (seen.append(s), setattr(net, "live", True))
        before = len(net.sent)
        r = bd.post_now("weekly-demand", ["x"], publish_first=True, again=True)
        bd.time.sleep = sleep
        assert seen == [10] and [s[0] for s in net.sent[before:]] == ["x"], (seen, r)
        net.sent = net.sent[:4]
        sp._configured["bluesky"] = True
        # incomplete: refused until confirmed, and nothing is posted
        m = make_weekly("weekly-demand2", complete=False)
        assert bd.post_now("weekly-demand2", ["x"], publish_first=True).get("needs_confirm")
        left = bd.load("weekly-demand2")
        assert left["state"] == "ready" and len(net.sent) == 4 and bd.post_to(left) == [], left  # nothing left armed


def test_a_published_brief_can_be_generated_again():
    origin()
    did = bd.weekly_id()
    m = make_weekly(did)
    m.update({"state": "published", "published_at": bd._iso(bd._now())})
    bd.store(m)
    r = bd.start_weekly_build()
    assert r.get("needs_new_edition") and not r.get("needs_force") and "new edition" in r["error"], r
    assert bd.load(did)["state"] == "published"
    # the build fails: the published brief stands
    started, popen, real = [], subprocess.Popen, bd.repo_root
    bd.subprocess.Popen = lambda *a, **k: started.append(a) or types.SimpleNamespace(pid=os.getpid())
    bd.repo_root = lambda: Path(TMP) / "no-such-repo"
    try:
        bd.start_weekly_build(force=True)
        assert "--again" in started[0][0] and bd.load(did)["state"] == "building"
        # killed: it reads as the published brief, and a second try still knows it
        dead = bd.load(did)
        dead["pid"] = 2 ** 22 + 1
        bd.store(dead)
        assert bd.get(did)["state"] == "published", bd.get(did)
        bd.start_weekly_build(force=True)
        assert "--again" in started[1][0]
        bd.subprocess.Popen = popen
        assert bd.build_weekly(again=True) == 1
    finally:
        bd.subprocess.Popen, bd.repo_root = popen, real
    after = bd.load(did)
    assert after["state"] == "published" and "the published one stands" in after["error"], after
    # a new edition waiting to be published is not deleted under the live page
    after.update({"state": "ready"})
    bd.store(after)
    assert "new edition" in bd.delete(did)["error"]
    shutil.rmtree(bd._dir(did))


def test_publishing_keeps_the_record_and_the_picture():
    bare = origin()
    show = lambda rel: subprocess.run(["git", "--git-dir", str(bare), "show", f"main:{bd._in_site(rel)}"], capture_output=True).stdout
    png = "site/assets/brief/2026-11-09.png"

    def draft(did, key, line="**Bearish: half risk.**", more=()):
        m = make_weekly(did)
        for rel in ("site/issue.json", "site/_data/announce.json"):
            f = bd._file(m, rel)
            f.write_text(json.dumps({**json.loads(f.read_text()), "issue": key, "call": {
                "close": "2026-11-13", "state": "bearish", "label": "Bearish", "stance": 0.5, "line": "**Bearish: half risk.**"}}))
        bd._file(m, png).parent.mkdir(parents=True, exist_ok=True)
        bd._file(m, png).write_bytes(b"\x89PNG\x00\xff")
        for x in (png, *more):
            m["files"].append(x)
            bd._file(m, x).write_bytes(b"\x89PNG\x00\xff")
        bd.store(m)
        f = bd._file(m, POST)
        f.write_text(f.read_text().replace("## Week ahead", f"{line}\n\n## Week ahead").replace(
            "date: 2026-11-09", 'image: "/assets/brief/2026-11-09.png"\ndate: 2026-11-09'))
        # the holdings: beside the draft, shown with it, in nothing that is published
        bd.private_path(did).write_text("| HOLDING | 2 bought |")
        return m
    real, bd._index_closes = bd._index_closes, lambda: [(date(2026, 11, 13), 100.0), (date(2026, 11, 20), 101.0)]
    try:
        draft("weekly-record", "2026-W46")
        assert "HOLDING" in bd.get("weekly-record")["private"] and "HOLDING" not in bd.get("weekly-record")["body"]
        assert not bd.publish("weekly-record").get("error")
        calls = json.loads(show("site/_data/calls.json"))
        assert [c["issue"] for c in calls["calls"]] == ["2026-W46"] and show(png) == b"\x89PNG\x00\xff", calls
        assert b"HOLDING" not in show(POST) and b"image:" in show(POST)
        everything = subprocess.run(["git", "--git-dir", str(bare), "grep", "-c", "HOLDING", "main"], capture_output=True).stdout
        assert everything == b"", everything
        # the owner took the stance out: not kept, not pictured, not in the data
        draft("weekly-record2", "2026-W45", line="**Corrected.**", more=["site/assets/brief/never.png"])
        assert not bd.publish("weekly-record2").get("error")
        calls = json.loads(show("site/_data/calls.json"))
        assert [c["issue"] for c in calls["calls"]] == ["2026-W46"], calls
        assert show(png) == b"" and b"image:" not in show(POST) and "call" not in json.loads(show("site/issue.json"))
    finally:
        bd._index_closes = real


def test_health_says_what_is_missing():
    d = lambda *a: datetime(*a)
    sun = d(2031, 11, 23, 13)
    did = bd.weekly_id(sun.date())
    make_weekly("weekly-2026-w40")  # there is a weekly brief here
    assert bd.health(sun) == ""  # the weekly run is off: a brief not built is the owner's choice
    bd.settings_set({"auto": "draft"})
    assert "not built" in bd.health(sun) and bd.health(d(2031, 11, 23, 10)) == "" and bd.health(d(2031, 11, 28, 13)) == ""
    m = make_weekly(did)
    assert bd.health(sun) == "" and "not published" in bd.health(d(2031, 11, 24, 13)), bd.health(d(2031, 11, 24, 13))
    m["complete"] = False
    bd.store(m)
    assert "incomplete" in bd.health(sun)
    m.update({"state": "failed", "error": "boom"})
    bd.store(m)
    assert "boom" in bd.health(sun)
    m["error"] = "the build was cancelled"
    bd.store(m)
    assert bd.health(sun) == ""
    m.update({"state": "published", "complete": True, "published_at": bd._iso(bd._now())})
    bd.store(m)
    assert bd.health(d(2031, 11, 24, 13)) == ""
    bd.settings_set(bd.DEFAULT_SETTINGS)
    shutil.rmtree(bd._dir(did))


def test_the_symbols_are_kept_for_the_owner_only():
    bd.keep_symbols(["aapl", " msft ", "", 5, "AAPL"])
    assert json.loads(bd.symbols_path().read_text()) == ["AAPL", "MSFT"]
    if os.name != "nt":  # Windows has no mode bits; the file is in the user's own profile
        assert bd.symbols_path().stat().st_mode & 0o077 == 0


def test_a_build_can_be_cancelled_and_the_brief_is_what_it_was():
    did = bd.weekly_id()
    assert "Nothing" in bd.cancel_build("weekly-none")["error"]
    m = make_weekly(did)
    # a stand-in for the build: its own session, a child of its own
    group = subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0
    p = subprocess.Popen([sys.executable, "-c", "import subprocess,sys,time\n"
                          "c = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'])\n"
                          "print(c.pid, flush=True); time.sleep(60)", "brief_drafts.py", "build-weekly"],
                         stdout=subprocess.PIPE, text=True, start_new_session=True, creationflags=group)
    child = int(p.stdout.readline())
    m.update({"state": "building", "pid": p.pid, "prev_ready": True})
    bd.store(m)
    bd.progress_path(did).write_text("{}")
    assert bd.get(did)["progress_path"] == str(bd.progress_path(did))
    import threading
    threading.Thread(target=p.wait, daemon=True).start()  # reaped, as a build's is
    r = bd.cancel_build(did)
    assert r.get("state") == "ready" and not r.get("note") and r["progress_path"] == "", r
    assert not bd.progress_path(did).exists()
    for _ in range(20):
        if not bd._alive(child):
            break
        bd.time.sleep(0.1)
    gone = not bd._alive(child) or (os.name != "nt" and "Z" in subprocess.run(
        ["ps", "-o", "stat=", "-p", str(child)], capture_output=True, text=True).stdout)
    assert gone, "the build's children end with it"
    # a build that finishes while Cancel waits for its turn is left alone
    q = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)", "brief_drafts.py", "build-weekly"],
                         start_new_session=True,
                         creationflags=group)
    m = bd.load(did)
    m.update({"state": "building", "pid": q.pid, "prev_ready": True})
    bd.store(m)
    out = []
    with bd.Lock(wait=True):  # putting the finished draft in place
        th = threading.Thread(target=lambda: out.append(bd.cancel_build(did)))
        th.start()
        bd.time.sleep(0.4)
        assert q.poll() is None, "never stopped in the middle of that"
        m.update({"state": "ready", "pid": None, "body_done": True})
        bd.store(m)
    th.join(10)
    assert "finished" in out[0]["error"] and q.poll() is None and bd.load(did)["body_done"], out
    # ...nor is another build that took its place
    m.update({"state": "building", "pid": q.pid})
    bd.store(m)
    real = bd.load
    first = dict(m)
    bd.load = lambda d: (setattr(bd, "load", real), first)[1]  # what Cancel saw
    m["pid"] = os.getpid()
    bd.store(m)
    assert "finished" in bd.cancel_build(did)["error"] and q.poll() is None and bd.load(did)["pid"] == os.getpid()
    q.kill()
    q.wait()
    # one that systemd started is not ours to stop
    m = bd.load(did)
    m.update({"state": "building", "pid": os.getpid(), "prev_ready": True})
    bd.store(m)
    assert "weekly run" in bd.cancel_build(did)["error"]
    shutil.rmtree(bd._dir(did))


# ── theme briefs ─────────────────────────────────────────────────────────────

FACTS = {"days": 30, "unknown": ["ZZZZ"], "insider_note": "",
         "companies": [{"ticker": "NVDA", "cik": 1045810, "name": "NVIDIA CORP", "sic": "Semiconductors",
                        "filings": [{"form": "8-K", "date": "2026-11-05", "url": "https://www.sec.gov/x"}]},
                       {"ticker": "AMD", "cik": 2488, "name": "ADVANCED MICRO_DEVICES", "sic": "", "filings": []}],
         "insiders": [{"symbol": "AMD", "insiders": 1, "value": 120000.0, "first_trade": "2026-11-03",
                       "last_trade": "2026-11-03"}]}


def test_theme_fixed_structure():
    r = bd.theme_create("AI chips", "Overview text.", FACTS)
    assert not r.get("error"), r
    heads = [ln for ln in r["body"].split("\n") if ln.startswith("## ")]
    assert heads == ["## The theme", "## The companies", "## Insider buying, last 30 days",
                     "## Recent SEC filings, last 30 days", "## Method and sources"], heads
    assert "ADVANCED MICRO\\_DEVICES" in r["body"] and "ZZZZ" in r["body"]
    assert r["url"].startswith(wb.SITE_URL + "/themes/ai-chips-") and r["url"] in r["x_text"]
    text = bd._file(bd.load(r["id"]), bd.load(r["id"])["main"]).read_text()
    assert f"permalink: \"/themes/{r['id'][len('theme-'):]}/\"" in text, text[:300]
    assert bd.THEME_DISCLAIMER in text
    # a second brief on the same theme the same day gets its own page
    r2 = bd.theme_create("AI chips", "", FACTS)
    assert r2["id"] != r["id"] and "_Write the overview here._" in r2["body"]
    assert "Give the theme a title" in bd.theme_create(" ", "", FACTS)["error"]


def test_overview_cannot_break_the_page():
    r = bd.theme_create("Safe", "Intro.\n{% endraw %}\n<!-- private -->\nrest", FACTS)
    assert not r.get("error"), r
    assert "endraw" not in r["body"] and "<!-- private -->" not in r["body"] and "rest" in r["body"]


def test_refused_save_changes_nothing():
    m = make_weekly("weekly-refused")
    before = bd._file(m, POST).read_text()
    r = bd.save(m["id"], body=bd.get(m["id"])["body"] + "\nnew line", x_text="no link")
    assert "link" in r["error"]
    assert bd._file(m, POST).read_text() == before and not bd.load(m["id"])["edited"]


def test_rebuild_guard_and_failed_rebuild_keeps_previous():
    m = make_weekly(bd.weekly_id())
    m["schedule_at"] = (datetime.now(timezone.utc) + timedelta(hours=2)).isoformat()
    bd.store(m)
    assert bd.build_weekly(if_unedited=True) == 0  # scheduled = approved: the timer leaves it
    assert bd.load(m["id"])["schedule_at"]
    real = bd.repo_root
    bd.repo_root = lambda: Path(TMP) / "no-such-repo"  # the generator fails
    try:
        assert bd.build_weekly() == 1
    finally:
        bd.repo_root = real
    after = bd.load(m["id"])
    assert after["state"] == "ready" and "previous build" in after["error"], after
    assert bd._file(after, POST).exists()


def test_tick_records_a_failing_publish_and_goes_on():
    origin()
    bad = make_weekly("weekly-bad")
    bad["schedule_at"] = (datetime.now(timezone.utc) - timedelta(minutes=1)).isoformat()
    bad["files"] = bad["files"] + ["site/missing.md"]  # copying it raises
    bd.store(bad)
    good = make_weekly("weekly-good")
    good["schedule_at"] = bad["schedule_at"]
    bd.store(good)
    bd.tick(log=lambda *_: None)
    assert "scheduled publish failed" in bd.load("weekly-bad")["error"]
    assert bd.load("weekly-bad")["schedule_at"]  # retried next tick
    assert bd.load("weekly-good")["state"] == "published"


def test_a_stored_note_is_not_a_call_error():
    m = make_weekly("weekly-note")
    m["error"] = "rebuild failed (x); this is the previous build"
    bd.store(m)
    r = bd.save(m["id"], post_x=True)
    assert "error" not in r and "previous build" in r["note"], r
    # an X-text-only correction counts as corrected (Revert, the timer's guard)
    r = bd.save(m["id"], x_text=f"Changed {URL}")
    assert r["edited"], r


def test_theme_briefs_are_not_weekly_issues():
    r = bd.theme_create("Grid", "x", FACTS)
    assert bd.load(r["id"])["main"].startswith("site/_themes/"), bd.load(r["id"])["main"]


def test_the_site_checkout_may_be_anywhere_and_may_move():
    """The site repository is found beside finterm's checkout, and moving both
    leaves the publishing worktree working (its link is an absolute path)."""
    # Resolved, and compared as files rather than as spellings: on Windows the
    # temp folder is given in its short form (RUNNER~1) and git answers with
    # the long one, so two names for one folder compared unequal.
    root = Path(tempfile.mkdtemp(prefix="briefs-moved-")).resolve()
    keep = (bd.repo_root, bd.worktree, os.environ.pop("FINTERM_SITE_REPO", None))
    try:
        old = root / "old"
        old.mkdir()
        git("init", "-q", "--bare", "-b", "main", str(root / "origin.git"), cwd=root)
        git("init", "-q", "-b", "main", str(old / "finterm"), cwd=root)
        git("clone", "-q", str(root / "origin.git"), str(old / "site"), cwd=root)
        (old / "site/finterm").mkdir()
        (old / "site/finterm/_config.yml").write_text("title: t\n")
        git("checkout", "-q", "-B", "main", cwd=old / "site")
        git("add", ".", cwd=old / "site")
        git("-c", "user.name=t", "-c", "user.email=t@example.com", "commit", "-qm", "site", cwd=old / "site")
        git("push", "-q", "origin", "main", cwd=old / "site")
        bd.worktree = lambda: root / "wt"
        bd.repo_root = lambda: old / "finterm"
        assert os.path.samefile(bd.site_repo(), old / "site"), bd.site_repo()
        bd._ensure_worktree()
        old.rename(root / "new")
        bd.repo_root = lambda: root / "new/finterm"
        assert os.path.samefile(bd.site_repo(), root / "new/site"), bd.site_repo()
        bd._ensure_worktree()
        assert bd._git("status", "--porcelain") == "", bd._git("status", "--porcelain")
    finally:
        bd.repo_root, bd.worktree = keep[:2]
        if keep[2] is not None:
            os.environ["FINTERM_SITE_REPO"] = keep[2]
        shutil.rmtree(root, ignore_errors=True)


def test_tickers_parsed():
    assert bd.parse_tickers("nvda, $AMD;  brk.b  nvda") == ["NVDA", "AMD", "BRK.B"]
    assert bd.slugify("AI chips: who makes it?") == "ai-chips-who-makes-it"


def main():
    for t in [v for k, v in sorted(globals().items()) if k.startswith("test_") and callable(v)]:
        try:
            t()
            print(f"ok   {t.__name__}")
        except AssertionError as e:
            print(f"FAIL {t.__name__}: {e}")
            FAILURES.append(t.__name__)
        except Exception:
            import traceback
            print(f"ERROR: {t.__name__}")
            traceback.print_exc()
            FAILURES.append(t.__name__)
    print()
    if FAILURES:
        print(f"{len(FAILURES)} failure(s): {', '.join(FAILURES)}")
        return 1
    print("all brief draft tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
