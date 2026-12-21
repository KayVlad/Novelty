// Optional end-to-end check with the real C++ server and Playwright's Chromium.
const assert = require('node:assert/strict');
const {spawn} = require('node:child_process');
const readline = require('node:readline');
const {once} = require('node:events');
const {chromium} = require('playwright-core');

async function run() {
  const driver = spawn(process.argv[2], [], {stdio:['pipe','pipe','inherit']});
  let browser;
  try {
    const [port] = await once(readline.createInterface({input:driver.stdout}), 'line');
    const send = text => driver.stdin.write(text + '\n');
    const errors = [];
    browser = await chromium.launch({executablePath:process.env.CHROMIUM});
    const context = await browser.newContext({permissions:['clipboard-write','clipboard-read']});
    const page = await context.newPage();
    page.on('pageerror', e => errors.push(e.message));
    // Keep a handle to the real connection so the test can simulate a tab disconnect.
    await page.addInitScript(() => {
      window.WebSocket = class extends WebSocket {
        constructor(...args) { super(...args); window.testSocket = this; }
      };
    });
    page.setDefaultTimeout(5000);
    const count = n => page.waitForFunction(n => document.querySelectorAll('article').length === n,n);
    const screenshot = async name => {
      if (process.env.READER_SCREENSHOT_DIR)
        await page.screenshot({path:process.env.READER_SCREENSHOT_DIR + '/' + name + '.png'});
    };
    await page.setViewportSize({width:980,height:680});
    send('「おはよう。今日も早いね。」');
    await page.goto('http://127.0.0.1:' + port);
    await count(1);
    assert.equal(await page.textContent('#title'),'夏の便り');
    assert.equal(await page.textContent('#status'),'Live');
    send('窓の外では、蝉がもう鳴き始めていた。');
    send('「ねえ、覚えてる？　昔、二人でここに来たこと」');
    send('どこか懐かしい、潮の香りがした。');
    send('「夏が終わる前に、もう一度あの海を見に行こうよ」');
    await count(5);
    await screenshot('reader');
    await page.click('#pause');
    send('春の風が吹いた。');
    send('月が海を照らす。');
    await page.waitForFunction(() => document.querySelector('#pause').textContent.includes('(2)'));
    await count(5);
    await page.click('#pause');
    await count(7);
    assert.equal(await page.getAttribute('#follow','aria-pressed'),'true');
    await page.click('#copy');
    assert.equal(await page.evaluate(() => navigator.clipboard.readText()), '月が海を照らす。');
    await page.setViewportSize({width:330,height:620});
    await page.click('#appearance');
    await page.selectOption('#theme','paper');
    await page.selectOption('#face','serif');
    await screenshot('settings');
    await page.click('#close');
    await page.click('#follow');
    await page.evaluate(() => {
      const first=document.querySelector('article .text');
      document.querySelector('main').scrollTop=0;
      getSelection().selectAllChildren(first);
    });
    send('<img src=x onerror=alert()>');
    await page.waitForTimeout(170);
    assert.equal(await page.evaluate(() => getSelection().toString()),'「おはよう。今日も早いね。」');
    assert.equal(await page.evaluate(() => document.querySelector('main').scrollTop),0);
    await screenshot('selection');
    await page.evaluate(() => getSelection().removeAllRanges());
    await count(8);
    assert.equal(await page.locator('#log img').count(),0);
    await page.click('#jump');
    await page.locator('article:last-child [aria-label="Remove line"]').click();
    await count(7);
    await page.reload();
    await count(7);
    assert.equal(await page.getAttribute('html','data-theme'),'paper');
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth),330);
    await page.click('#appearance');
    await page.click('#clear');
    await page.click('#clear');
    await page.reload();
    await page.waitForFunction(() => document.querySelector('#status').textContent === 'Live');
    await count(0);
    await page.evaluate(() => window.testSocket.close());
    await page.waitForFunction(() => document.querySelector('#status').dataset.live === 'false');
    send('再開');
    await count(1);
    assert.equal(await page.textContent('article .text'), '再開');
    await page.locator('article .text').hover();
    await page.keyboard.down('Shift');
    send('辞書');
    await page.waitForFunction(() => !document.querySelector('#jump').hidden);
    await count(1);
    await page.keyboard.up('Shift');
    await count(2);
    await page.click('#jump');
    await page.evaluate(() => document.querySelector('main').focus());
    await page.keyboard.press('Space');
    send('paused');
    await page.waitForFunction(() => document.querySelector('#pause').textContent.includes('(1)'));
    await page.keyboard.press('Space');
    await count(3);
    for(let i=0;i<510;++i) send('行'+i);
    await count(500);
    await page.waitForFunction(() => document.querySelector('article:last-child p').textContent==='行509');
    await page.reload();
    await count(200);
    await screenshot('mobile');
    send('/new');
    await page.waitForFunction(() => document.querySelector('#title').textContent === 'New session');
    await count(0);
    send('次のゲーム');
    await count(1);
    assert.deepEqual(errors,[]);
    console.log('Reader passed: replay, pause, copy, selection, text safety, clear, history limit, reconnect, new game');
  } finally {
    driver.stdin.end();
    if (browser) await browser.close();
  }
}
run().catch(e => { console.error(e); process.exitCode = 1; });
