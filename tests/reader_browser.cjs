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
    // Exercise the new tab without sending sample dialogue to the website.
    await context.route('https://www.deepl.com/**', route => route.fulfill({contentType:'text/html',body:'DeepL test'}));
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
    const newest = page.locator('article:first-child .text');
    const topGap = () => page.evaluate(() => document.querySelector('article').getBoundingClientRect().top
      - document.querySelector('main').getBoundingClientRect().top);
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
    assert.equal(await newest.textContent(),'「夏が終わる前に、もう一度あの海を見に行こうよ」');
    assert.equal(await page.textContent('article:last-child .text'),'「おはよう。今日も早いね。」');
    await screenshot('reader');
    await page.click('#pause');
    send('春の風が吹いた。');
    send('月が海を照らす。');
    await page.waitForFunction(() => document.querySelector('#pause').textContent.includes('(2)'));
    await count(5);
    await page.click('#pause');
    await count(7);
    assert.equal(await newest.textContent(),'月が海を照らす。');
    assert.equal(await page.textContent('article:nth-child(2) .text'),'春の風が吹いた。');
    assert.equal(await page.getAttribute('#follow','aria-pressed'),'true');
    const first = page.locator('article').first();
    const translate = first.locator('.translate');
    const result = first.locator('.translation');
    const openDeepL = async hash => {
      const before = await first.boundingBox();
      const [tab] = await Promise.all([page.waitForEvent('popup'), translate.click()]);
      const web = new URL(tab.url());
      assert.equal(web.origin,'https://www.deepl.com');
      assert.equal(decodeURIComponent(web.hash),hash);
      assert.ok(await result.isHidden());
      assert.deepEqual(await first.boundingBox(),before);
      await tab.close();
    };
    await openDeepL('#ja/en/月が海を照らす。');
    send('/deepl');
    await page.waitForFunction(() => document.querySelector('#deepLMode').textContent.includes('quota'));
    await translate.click();
    await page.waitForFunction(() => document.querySelector('.translation').textContent === 'The moon lights the sea.');
    assert.equal(await result.getAttribute('lang'),'EN-US');
    const readings = first.locator('.readings span');
    const layout = () => newest.evaluate(el => {
      const range = document.createRange();
      return [...el.textContent].map((_, i) => {
        range.setStart(el.firstChild,i);
        range.setEnd(el.firstChild,i+1);
        return range.getBoundingClientRect().toJSON();
      });
    });
    if (process.env.READER_SUDACHI) {
      const before = await layout();
      await newest.click({position:{x:10,y:22}});
      await readings.waitFor();
      assert.equal(await readings.textContent(),'つき');
      assert.deepEqual(await layout(),before);
      await newest.click({position:{x:10,y:22}});
      assert.equal(await readings.count(),0);
      assert.deepEqual(await layout(),before);
      await first.locator('.furigana').click();
      assert.deepEqual(await readings.allTextContents(),['つき','うみ','て']);
      assert.deepEqual(await layout(),before);
      await screenshot('readings');
      await newest.evaluate(text => getSelection().selectAllChildren(text));
      await page.keyboard.press('Control+c');
      assert.equal(await page.evaluate(() => navigator.clipboard.readText()), '月が海を照らす。');
      await page.evaluate(() => getSelection().removeAllRanges());
    }
    await page.click('#copy');
    assert.equal(await page.evaluate(() => navigator.clipboard.readText()), '月が海を照らす。');
    if (process.env.READER_SUDACHI) await first.locator('.furigana').click();
    await translate.click();
    assert.ok(await result.isHidden());
    await page.click('#appearance');
    await page.selectOption('#target','DE');
    await page.click('#close');
    await translate.click();
    await page.waitForFunction(() => document.querySelector('#notice').textContent.includes('usage limit'));
    await page.click('#appearance');
    await page.locator('#topMargin').fill('160');
    await page.click('#close');
    assert.equal(await topGap(),160);
    await page.setViewportSize({width:560,height:180});
    assert.equal(await topGap(),0);
    assert.ok(await newest.evaluate(el => el.getBoundingClientRect().bottom <= document.querySelector('footer').getBoundingClientRect().top));
    await screenshot('compact');
    await page.setViewportSize({width:330,height:620});
    assert.equal(await topGap(),160);
    if (process.env.READER_SUDACHI) {
      const before = await layout();
      await first.locator('.furigana').click();
      assert.deepEqual(await layout(),before);
      await first.locator('.furigana').click();
      assert.deepEqual(await layout(),before);
    }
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
    await page.waitForFunction(() => document.querySelector('#jump').textContent.includes('1 new'));
    assert.equal(await page.evaluate(() => getSelection().toString()),'月が海を照らす。');
    assert.equal(await page.evaluate(() => document.querySelector('main').scrollTop),0);
    await screenshot('selection');
    await page.evaluate(() => getSelection().removeAllRanges());
    await count(8);
    assert.equal(await page.locator('#log img').count(),0);
    await page.click('#jump');
    await page.locator('article:first-child [aria-label="Remove line"]').click();
    await count(7);
    await page.reload();
    await count(7);
    assert.equal(await page.getAttribute('html','data-theme'),'paper');
    assert.equal(await topGap(),160);
    assert.equal(await newest.textContent(),'月が海を照らす。');
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth),330);
    await page.click('#appearance');
    await page.click('#reset');
    assert.equal(await topGap(),12);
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
    await page.waitForFunction(() => document.querySelector('article:first-child p').textContent==='行509');
    assert.equal(await page.textContent('article:last-child p'),'行10');
    assert.equal(await topGap(),12);
    await page.locator('article:last-child .translate').evaluate(button => button.click());
    await page.waitForFunction(() => document.querySelector('#notice').textContent.includes('expired'));
    await page.evaluate(() => document.querySelector('main').scrollTop = 300);
    await page.waitForFunction(() => document.querySelector('#follow').getAttribute('aria-pressed') === 'false');
    const older = page.getByText('行505',{exact:true});
    const previousTop = (await older.boundingBox()).y;
    for(let i=510;i<530;++i) send('行'+i);
    await page.waitForFunction(() => document.querySelector('article:first-child p').textContent==='行529');
    assert.ok(Math.abs((await older.boundingBox()).y - previousTop) <= 1);
    await page.locator('main').press('Home');
    assert.equal(await topGap(),12);
    await page.reload();
    await count(200);
    assert.equal(await newest.textContent(),'行529');
    assert.equal(await page.textContent('article:last-child p'),'行330');
    await screenshot('mobile');
    send('/new');
    await page.waitForFunction(() => document.querySelector('#title').textContent === 'New session');
    await count(0);
    send('次のゲーム');
    await count(1);
    send('/ruby');
    await count(2);
    await first.locator('.furigana').click();
    await readings.waitFor();
    assert.equal(await readings.textContent(),'ななみ');
    await openDeepL('#ja/en/七海');
    assert.deepEqual(errors,[]);
    console.log('Reader passed: stack, margin, furigana, DeepL, replay, pause, copy, selection, text safety, clear, history limit, reconnect, new game');
  } finally {
    driver.stdin.end();
    if (browser) await browser.close();
  }
}
run().catch(e => { console.error(e); process.exitCode = 1; });
