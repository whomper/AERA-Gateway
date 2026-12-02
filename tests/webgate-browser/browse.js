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

function snapshot(url, cookie, form, from) {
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
      r.on("end", () => ok([r.statusCode, b]));
    }).on("error", no);
    q.end(form || undefined);
  });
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
  } finally {
    await ctx.close();
  }
})().catch(e => fail(String(e)));
