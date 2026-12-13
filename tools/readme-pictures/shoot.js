// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 AERA | Erez Yaary
// The README's pictures (tools/readme-pictures/make.sh): the dashboard, its
// Configure pages and one service's page, in a real Chromium.
const { chromium } = require('playwright');
const [port, admin, out] = process.argv.slice(2);
(async () => {
  const b = await chromium.launch();
  const p = await b.newPage({ viewport: { width: 1280, height: 900 }, deviceScaleFactor: 1, colorScheme: 'light',
                              ignoreHTTPSErrors: true });
  await p.goto('http://127.0.0.1:' + port + '/');
  await p.waitForTimeout(1500);
  await p.setViewportSize({ width: 1280, height: 1140 });
  await p.screenshot({ path: out + '/dashboard.png' });
  await p.setViewportSize({ width: 1280, height: 900 });
  await p.goto('https://127.0.0.1:' + admin + '/');
  await p.fill('input[name=password]', 'pictures only');
  await p.click('button[type=submit]');
  await p.waitForSelector('a[href="/s/web"]');
  await p.screenshot({ path: out + '/configure.png', fullPage: true });
  await p.click('a[href="/s/web"]');
  await p.waitForSelector('text=went to');
  await p.screenshot({ path: out + '/configure-service.png', fullPage: true });
  await b.close();
})().catch(e => { console.error(e); process.exit(1); });
