'use strict';
const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function png(width, height) {
    const data = Buffer.from('89504e470d0a1a0a0000000d494844520000000000000000', 'hex');
    data.writeUInt32BE(width, 16);
    data.writeUInt32BE(height, 20);
    return data;
}

async function open(ownCover = false) {
    const calls = [];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/own-cover.js', 'app/main.js'],
        backend: { handle(command, data) {
            if (command === 'get-games') return [
                { key: 'show23', ownCover },
                { key: 'fixture', displayName: 'Fixture', commands: { status: 'get-fixture' } }
            ];
            if (command === 'get-settings') return { language: 'en', playerName: 'Player' };
            if (command === 'save-cover' || command === 'remove-cover') {
                calls.push({ command, data });
                return view.success;
            }
            return null;
        } }
    });
    view.id = key => view.document.getElementById(key);
    view.calls = calls;
    view.success = true;
    view.window.Blob = Blob;
    view.window.createImageBitmap = async () => {
        view.decodes++;
        if (view.broken) throw new Error('unreadable');
        return { ...view.size, close() { view.closed = true; } };
    };
    view.decodes = 0;
    const create = view.document.createElement.bind(view.document);
    view.document.createElement = tag => {
        if (tag !== 'canvas') return create(tag);
        const canvas = {
            getContext: () => ({
                fillRect() {},
                drawImage(image, ...args) { view.crop = args; }
            }),
            toDataURL(type, quality) {
                assert.equal(type, 'image/jpeg');
                assert.equal(quality, 0.9);
                view.output = [canvas.width, canvas.height];
                return 'data:image/jpeg;base64,AAAA';
            }
        };
        return canvas;
    };
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    view.pick = async (bytes, size = bytes.length) => {
        const input = view.id('cover-file');
        input.files = [{ size, arrayBuffer: async () => {
            view.reads++;
            return Uint8Array.from(bytes).buffer;
        } }];
        input.dispatchEvent(new view.window.Event('change'));
        await view.clock.advance(0);
    };
    view.reads = 0;
    return view;
}

test('cover: choose through the pad, crop centrally, update both images and return focus after reset', async () => {
    const view = await open();
    const { id, window } = view;
    const card = id('hero-card');
    const thumb = id('show23').querySelector('img');
    const banner = id('home-hero').style.backgroundImage;
    assert.equal(id('cover-reset').hidden, true);
    let picked = false;
    id('cover-file').addEventListener('click', () => { picked = true; });
    id('cover-choose').focus();
    window.FocusNav.press('Enter', 'pad');
    assert.equal(picked, true);
    view.size = { width: 4000, height: 1800 };
    await view.pick(png(4000, 1800));
    assert.deepEqual(view.output, [1024, 1536]);
    assert.deepEqual(view.crop, [1400, 0, 1200, 1800, 0, 0, 1024, 1536]);
    assert.equal(view.closed, true);
    assert.equal(view.calls[0].command, 'save-cover');
    assert.deepEqual({ ...view.calls[0].data }, { game: 'show23', jpeg: 'AAAA' });
    const url = card.getAttribute('src');
    assert.match(url, /^\/covers\/show23\.jpg\?v=\d+$/);
    assert.equal(thumb.getAttribute('src'), url);
    assert.equal(thumb.hasAttribute('srcset'), false);
    assert.equal(card.hasAttribute('srcset'), false);
    assert.equal(id('home-hero').style.backgroundImage, banner);
    assert.equal(id('cover-result').textContent, window.LauncherI18n.t('cover.saved'));
    view.size = { width: 200, height: 600 };
    await view.pick(png(200, 600));
    assert.deepEqual(view.output, [200, 300]);
    assert.deepEqual(view.crop, [0, 150, 200, 300, 0, 0, 200, 300]);
    assert.notEqual(card.getAttribute('src'), url);
    assert.equal(id('cover-reset').hidden, false);
    id('cover-reset').focus();
    window.FocusNav.press('Enter', 'pad');
    await view.clock.advance(0);
    assert.equal(view.calls.at(-1).command, 'remove-cover');
    assert.equal(view.calls.at(-1).data.game, 'show23');
    assert.equal(id('cover-reset').hidden, true);
    assert.equal(view.document.activeElement, id('cover-choose'));
    assert.equal(card.getAttribute('src'), './assets/img/show23-card.png');
    assert.equal(thumb.getAttribute('srcset'), './assets/img/show23-thumb-2x.png 2x');
    assert.equal(id('cover-result').textContent, window.LauncherI18n.t('cover.restored'));
});

test('cover: reject oversized files before reading and bad headers before decoding', async () => {
    const view = await open();
    const result = () => view.id('cover-result').textContent;
    await view.pick(png(2, 3), 20 * 1024 * 1024 + 1);
    assert.equal(view.reads, 0);
    assert.equal(result(), view.window.LauncherI18n.t('cover.tooBig'));
    for (const bytes of [Buffer.from('<svg/>'), Buffer.from('GIF89a'), png(8193, 1), png(0, 1),
        Buffer.from('ffd8ffc000110820010001', 'hex'), Buffer.from('RIFF0000WEBPVP8X')]) {
        await view.pick(bytes);
        assert.equal(result(), view.window.LauncherI18n.t('cover.unreadable'));
    }
    assert.equal(view.decodes, 0);
    view.broken = true;
    await view.pick(png(8192, 8192), 20 * 1024 * 1024);
    assert.equal(view.decodes, 1);
    assert.equal(result(), view.window.LauncherI18n.t('cover.unreadable'));
    assert.equal(view.calls.length, 0);
});

test('cover: JPEG and WebP headers, failed save and missing image restore the original art once', async () => {
    const view = await open(true);
    const { id } = view;
    const card = id('hero-card');
    const thumb = id('show23').querySelector('img');
    const previous = card.getAttribute('src');
    assert.match(previous, /^\/covers\/show23\.jpg/);
    view.size = { width: 2, height: 3 };
    view.success = false;
    for (const bytes of [Buffer.from('ffd8ffc00011080003000203010000020000030000', 'hex'),
        Buffer.from('524946461600000057454250565038580a00000000000000010000020000', 'hex')]) {
        await view.pick(bytes);
        assert.equal(id('cover-result').textContent, view.window.LauncherI18n.t('cover.failed'));
        assert.equal(card.getAttribute('src'), previous);
        assert.equal(thumb.getAttribute('src'), previous);
    }
    assert.equal(view.calls.length, 2);
    view.success = true;
    await view.pick(png(2, 3));
    assert.equal(id('cover-result').textContent, view.window.LauncherI18n.t('cover.saved'));
    thumb.onerror();
    assert.equal(id('cover-result').hidden, true);
    assert.equal(thumb.onerror, null);
    assert.equal(card.onerror, null);
    assert.equal(id('cover-reset').hidden, false);
    id('cover-reset').click();
    await view.clock.advance(0);
    assert.equal(view.calls.at(-1).command, 'remove-cover');
    assert.equal(id('cover-reset').hidden, true);
    assert.equal(card.getAttribute('src'), './assets/img/show23-card.png');
    assert.equal(thumb.getAttribute('src'), './assets/img/show23-thumb.png');
});

test('cover: a game with no settings or artwork can use and restore its own picture', async () => {
    const view = await open();
    const { id } = view;
    id('fixture').click();
    await view.clock.advance(0);
    assert.equal(id('game-settings-open').hidden, false);
    id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(id('game-settings-graphics').hidden, true);
    assert.equal(id('game-settings-updates').hidden, true);
    view.size = { width: 20, height: 30 };
    await view.pick(png(20, 30));
    assert.equal(view.calls[0].data.game, 'fixture');
    assert.equal(id('hero-card').hidden, false);
    assert.equal(id('fixture').querySelector('img').getAttribute('src'), id('hero-card').getAttribute('src'));
    id('hero-card').onerror();
    assert.equal(id('hero-card-blank').hidden, false);
    assert.equal(id('fixture').querySelector('.nav-thumb-blank').hidden, false);
    assert.equal(id('fixture').querySelector('img'), null);
});

test('cover: every language translates all nine strings and the settings controls', async () => {
    const { window, id, document } = await open();
    const i18n = window.LauncherI18n;
    const english = {};
    for (const language of ['en', 'es', 'fr', 'ru']) {
        i18n.setLanguage(language);
        i18n.applyStaticTranslations();
        for (const name of ['title', 'help', 'choose', 'reset', 'saved', 'restored', 'unreadable', 'tooBig', 'failed']) {
            const key = 'cover.' + name;
            assert.notEqual(i18n.t(key), key);
            if (language === 'en') english[key] = i18n.t(key);
            else assert.notEqual(i18n.t(key), english[key]);
        }
        assert.equal(document.querySelector('[data-i18n="cover.title"]').textContent, i18n.t('cover.title'));
        assert.equal(id('cover-help').textContent, i18n.t('cover.help'));
        assert.equal(id('cover-choose').textContent, i18n.t('cover.choose'));
        assert.equal(id('cover-reset').textContent, i18n.t('cover.reset'));
    }
});
