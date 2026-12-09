// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 AERA | Erez Yaary
// A real Chromium through dashgate's admin pages (tests/admin-browser.sh):
// sign in, a wrong password first, open a service, save a change, restart
// it, sign out, and a service page refused after. What a browser sends
// (its Origin, its cookies) is what's tested, not what the code expects
// (1.63's sign-in failed in every browser while the unit tests passed).
const { chromium } = require('playwright');
const base = 'https://127.0.0.1:' + process.argv[2];
function fail(why) { console.error('FAIL: ' + why); process.exit(1); }
(async () => {
  const b = await chromium.launch();
  const p = await b.newPage({ ignoreHTTPSErrors: true });   // (the Pi's own certificate, trusted once by hand)
  const posts = [];
  p.on('request', r => { if (r.method() === 'POST') posts.push(r.headers()['origin'] || '(none)'); });
  await p.goto(base + '/');
  await p.fill('input[name=password]', 'wrong');
  await p.click('button[type=submit]');
  await p.waitForSelector('text=Wrong password.', { timeout: 10000 }).catch(() => fail('no "Wrong password."'));
  await p.fill('input[name=password]', 'tea at four');
  await p.click('button[type=submit]');
  await p.waitForSelector('a[href="/s/web"]', { timeout: 10000 }).catch(async () =>
    fail('not signed in: ' + (await p.textContent('body')).slice(0, 200)));
  // the automatic update, on the first page: set to every 12 hours
  await p.waitForSelector('text=Automatic update', { timeout: 10000 }).catch(() => fail('no automatic update card'));
  await p.fill('form[action="/auto"] input[name=every]', '12');
  await p.click('form[action="/auto"] >> text=Save');
  await p.waitForSelector('text=Done.', { timeout: 15000 }).catch(() => fail('the automatic update not set'));
  await p.click('a[href="/s/web"]');
  await p.waitForSelector('text=192.168.1.60 went to example.org', { timeout: 15000 }).catch(() => fail('no log'));
  await p.fill('input[name=allow]', '192.168.1.60, 192.168.1.61');
  await p.click('form[action="/s/web"] >> text=Save');
  await p.waitForSelector('text=Done', { timeout: 15000 }).catch(() => fail('the change not done'));
  await p.click('text=Restart webgate');
  await p.waitForSelector('text=Done', { timeout: 15000 }).catch(() => fail('the restart not done'));
  await p.click('text=Sign out');
  await p.waitForSelector('input[type=password]', { timeout: 10000 }).catch(() => fail('not signed out'));
  await p.goto(base + '/s/web');
  if (!(await p.locator('input[type=password]').count())) fail('a service page after signing out');
  console.log('origins: ' + JSON.stringify(posts));
  await b.close();
  console.log('ok: a real Chromium signed in (after a wrong password), set the automatic update, read a log, saved a change, restarted, signed out');
})().catch(e => fail(String(e)));
