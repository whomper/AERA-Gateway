// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 AERA | Erez Yaary
// webgate-ext in a real Chromium (Playwright), as the Gateway's browser:
// EWeb's cookies handed over with a snapshot reach the page, Cloudflare's
// don't, one by the name of the browser's own never replaces it, and once
// the snapshot is sent the browser holds none of them (decided 2 Dec 2026).
//   node browse.js PROFILE GATEWAY_PORT SITE_PORT
const { chromium } = require("playwright");
const http = require("http");
const path = require("path");
const [profile, port, site] = process.argv.slice(2);
const ext = path.resolve(__dirname, "../../gateway/webgate-ext");
const home = "http://127.0.0.1:" + site + "/";

function fail(why) { console.error("FAIL: " + why); process.exit(1); }

function snapshot(url, cookie, form, from, got) {
  const headers = {"X-Gateway-Snapshot": "1"};
  if (cookie) headers.Cookie = cookie;
  if (form) {
    headers["Content-Type"] = "application/x-www-form-urlencoded";
    headers["Content-Length"] = Buffer.byteLength(form);
    headers.Referer = from;
  }
  return new Promise((ok, no) => {
    const q = http.request({host: "127.0.0.1", port: port, path: url, method: form ? "POST" : "GET",
                            headers: headers, timeout: 60000}, r => {
      let b = "";
      r.on("data", d => b += d);
      r.on("end", () => { if (got) got.headers = r.headers; ok([r.statusCode, b]); });
    }).on("error", no);
    q.end(form || undefined);
  });
}

// a press in a snapshot, as EWeb sends it (EWeb's protocol, 7 Dec 2026)
function press(page, el, cookie) {
  const body = "page=" + page + "&el=" + el;
  const headers = {"Content-Type": "application/x-www-form-urlencoded", "Content-Length": Buffer.byteLength(body)};
  if (cookie) headers.Cookie = cookie;
  return new Promise((ok, no) => {
    const q = http.request({host: "127.0.0.1", port: port, path: "http://webgate/press", method: "POST",
                            headers: headers, timeout: 60000}, r => {
      let b = "";
      r.on("data", d => b += d);
      r.on("end", () => ok([r.statusCode, b, r.headers["content-type"]]));
    }).on("error", no);
    q.end(body);
  });
}

function mark(page, id) {
  const m = new RegExp('<[a-z]+ [^>]*id="' + id + '"[^>]*data-gw-press="(\\d+)"').exec(page);
  return m ? m[1] : null;
}

(async () => {
  const ctx = await chromium.launchPersistentContext(profile, {headless: false,
    args: ["--headless=new", "--disable-extensions-except=" + ext, "--load-extension=" + ext]});
  try {
    // the profile's own login, kept on disk
    await ctx.addCookies([{name: "member", value: "the-browsers-own", url: home,
                           expires: Math.floor(Date.now() / 1000) + 86400}]);
    let status, page;
    for (let i = 0; i < 20; i++) {          // webgate-ext asks once it is up
      [status, page] = await snapshot(home + "a", "member=tea-at-four; other=x; cf_clearance=pass; __cf_bm=b");
      if (status === 200) break;
      await new Promise(ok => setTimeout(ok, 1000));
    }
    if (status !== 200) fail("no snapshot: " + status + " " + page.slice(0, 200));
    if (!page.includes("jar[member=the-browsers-own; other=x]"))
      fail("the page didn't get EWeb's cookies, the browser's own kept, and only those: " + page);
    console.log("ok: EWeb's cookies reach the page, Cloudflare's don't, the browser's own isn't replaced");
    const jar = (await ctx.cookies(home)).map(c => c.name + "=" + c.value + (c.expires > 0 ? "" : " (session)"));
    if (JSON.stringify(jar) !== JSON.stringify(["member=the-browsers-own"]))
      fail("after the snapshot the browser holds " + JSON.stringify(jar));
    [status, page] = await snapshot(home + "b");
    if (status !== 200 || !page.includes("jar[member=the-browsers-own]"))
      fail("the next page carried EWeb's cookies: " + page);
    console.log("ok: after the snapshot the browser holds none of them, its own as it was");
    // a form through the browser: sent from its page, the page after it back
    [status, page] = await snapshot(home + "login", "sid=from-eweb",
                                    "user=a&pass=tea+at+four&token=x%26y", home + "b");
    const origin = "http://127.0.0.1:" + site;
    if (status !== 200 || !page.includes("posted[user=a&amp;pass=tea+at+four&amp;token=x%26y] origin[" + origin +
                                         "] type[application/x-www-form-urlencoded]"))
      fail("the form didn't go as its page would send it: " + status + " " + page);
    const after = (await ctx.cookies(home)).map(c => c.name + "=" + c.value).sort();
    if (JSON.stringify(after) !== JSON.stringify(["member=the-browsers-own", "sid=the-sites-login"]))
      fail("after the form the browser holds " + JSON.stringify(after));
    console.log("ok: a form sent from its page by the browser, the site's login kept, EWeb's cookie gone");
    // presses: what the page's scripts take a press of is marked; a press
    // brings back what it changed, or the page it went to
    const got = {};
    // (the forum's spinner flips a class every 100 ms: neither the
    // snapshot nor a press waits that out; EWeb, 12 Dec 2026)
    let t1 = Date.now();
    [status, page] = await snapshot(home + "forum", null, null, null, got);
    if (Date.now() - t1 > 5000)
      fail("the forum's snapshot waited out its spinner: " + (Date.now() - t1) + " ms");
    const token = got.headers["x-gateway-press-page"];
    if (status !== 200 || !/^[0-9a-f-]{1,23}$/.test(token || ""))
      fail("the snapshot names no page for presses: " + status + " " + JSON.stringify(got.headers));
    const ql = mark(page, "ql"), go = mark(page, "go"), deleg = mark(page, "deleg"), dmb = mark(page, "dmb");
    if (!ql || !go || !deleg || !dmb || mark(page, "plain") || /<a [^>]*href="\/faq"[^>]*data-gw-press/.test(page))
      fail("the presses aren't marked as they should be: " + page);
    console.log("ok: Quick links, a scripted link and a line the document listens for marked; plain links not");
    let kind;
    t1 = Date.now();
    [status, page, kind] = await press(token, ql, "eweb=while-pressed");
    const pressTook = Date.now() - t1;
    if (pressTook > 2500)
      fail("Quick links' press waited out the spinner: " + pressTook + " ms");
    const lines = page.split("\n");
    if (status !== 200 || kind !== "application/x-gateway-changes" || lines[0] !== "EWEB-CHANGES 1" ||
        !/^R 1\.0\.0\.0 li \d+$/.test(lines[1]) || !page.includes("dropdown-visible") ||
        !page.includes('style="display: block;"') || !page.includes("/faq") || page.includes("<script"))
      fail("Quick links' press didn't bring the menu back: " + status + " " + kind + " " + page);
    // (the page's own unseen writes, a picture's src set again and a data-*
    // counter in 40 places, aren't parts: not the body, nor its feed)
    if (page.includes("a post") || page.includes("Delegated"))
      fail("Quick links' press sent the page's unseen writes, or the whole body: " + page.length + " bytes");
    const n = Number(lines[1].split(" ")[3]);
    // (the first part's bytes are its length, then a line end: other parts,
    // the spinner's class flipped meanwhile, may follow)
    const buf = Buffer.from(page), start = buf.indexOf("\n", buf.indexOf("\n") + 1) + 1;
    if (buf[start + n] !== 0x0a || !/^(R [0-9.]+ [a-z0-9]+ \d+\n[^]*\n)?$/.test(buf.slice(start + n + 1).toString().replace(/^R [0-9.]+ [a-z0-9]+ (\d+)\n/, "R 1 x $1\n")))
      fail("the part's length isn't its bytes: " + page);
    const left = (await ctx.cookies(home)).map(c => c.name).sort();
    if (JSON.stringify(left) !== JSON.stringify(["member", "sid"]))
      fail("EWeb's cookie stayed after the press: " + JSON.stringify(left));
    console.log("ok: Quick links pressed in the browser, the menu back as the part that changed (" + pressTook + " ms)");
    [status, page] = await press(token, deleg);
    if (status !== 200 || !/^EWEB-CHANGES 1\nR 1\.0\.3 p \d+\n<p id="out">answered<\/p>\n(R 1\.0\.4 i \d+\n<i [^\n]*\n)?$/.test(page))
      fail("the document's listener didn't answer: " + status + " " + page);
    console.log("ok: a press the document's own listener takes");
    // a menu its style sheet shows by a data-* attribute is a change
    // (Radix's [data-state=open]); the page's unstyled data-* writes aren't
    [status, page] = await press(token, dmb);
    if (status !== 200 || !page.includes('data-state="open"') || !page.includes("Sign out") || page.includes("a post"))
      fail("a menu shown by data-state didn't come back as its part: " + status + " " + page.slice(0, 300));
    console.log("ok: a menu its style sheet shows by data-state, back as the part that changed");
    [status, page] = await press("0000", ql);
    if (status !== 409)
      fail("a press of another page wasn't 409: " + status);
    [status, page] = await press(token, 99999);
    if (status !== 404)
      fail("a press of no element wasn't 404: " + status);
    console.log("ok: another page's press 409, no such element 404");
    // (it goes to a page whose text keeps changing: sent at AFTER_PRESS_MOST,
    // 4 s, not MOST, 8 s, as the press made EWeb wait already)
    t1 = Date.now();
    [status, page] = await press(token, go);
    const goTook = Date.now() - t1;
    if (status !== 200 || page !== "EWEB-CHANGES 1\nGO " + home + "busy\n")
      fail("the press that went elsewhere didn't say where: " + status + " " + page);
    if (goTook > 6500)
      fail("the page a press went to waited the whole MOST: " + goTook + " ms");
    [status, page] = await snapshot(home + "busy", null, null, null, got);
    if (status !== 200 || !page.includes("jar[") || !got.headers["x-gateway-press-page"])
      fail("the page it went to didn't come: " + status + " " + page);
    console.log("ok: a press that went to another page, that page kept for the Atari's next request (" + goTook + " ms)");
    // a picture Cloudflare's check keeps from webgate, on the host the tab
    // has passed it on: fetched by the tab's page, its pass staying in the
    // browser (a forum's avatars, 12 Dec 2026)
    [status, page] = await snapshot(home + "passed");
    if (status !== 200 || !page.includes("Welcome back"))
      fail("the forum's page didn't come: " + status + " " + page.slice(0, 200));
    const pic = await new Promise((ok, no) => {
      http.request({host: "127.0.0.1", port: port, path: home + "avatar.png", timeout: 60000,
                    headers: {"X-Gateway-Picture": "fit=60", "Accept": "image/png"}}, r => {
        const b = [];
        r.on("data", d => b.push(d));
        r.on("end", () => ok([r.statusCode, r.headers, Buffer.concat(b)]));
      }).on("error", no).end();
    });
    // (made smaller where webgate has Pillow; this job's Python may not)
    if (pic[0] !== 200 || !/^image\//.test(pic[1]["content-type"] || "") || pic[1]["cf-mitigated"] ||
        pic[2].length < 60)
      fail("the avatar didn't come through the tab: " + pic[0] + " " + JSON.stringify(pic[1]));
    console.log("ok: a picture behind the check fetched by the tab, made for EWeb (" + pic[2].length + " bytes)");
    // an app's empty loading shell is waited for (up to 20 s), not sent at
    // once: filled after 3 s, it comes with its text; never filled, it comes
    // as it is at about 20 s (EWeb, 12 Dec 2026)
    let t0 = Date.now();
    [status, page] = await snapshot(home + "shell-late");
    if (status !== 200 || !page.includes("The statements came"))
      fail("the shell went out before its app filled it: " + status + " " + page.slice(0, 300));
    console.log("ok: an app's loading shell waited for, sent once filled (" + (Date.now() - t0) + " ms)");
    // a loading screen with its own words, a hidden field and a logo is no
    // content either (13 Dec 2026)
    t0 = Date.now();
    [status, page] = await snapshot(home + "loader-late");
    if (status !== 200 || !page.includes("The invoice came"))
      fail("the loading screen went out before its app filled it: " + status + " " + page.slice(0, 300));
    console.log("ok: a loading screen with words waited for, sent once filled (" + (Date.now() - t0) + " ms)");
    t0 = Date.now();
    [status, page] = await snapshot(home + "shell-empty");
    const took = Date.now() - t0;
    if (status !== 200 || took < 15000 || took > 28000)
      fail("the shell that stays empty didn't come at about 20 s: " + status + " " + took + " ms");
    console.log("ok: a shell that stays empty sent as it is (" + took + " ms)");
  } finally {
    await ctx.close();
  }
})().catch(e => fail(String(e)));
