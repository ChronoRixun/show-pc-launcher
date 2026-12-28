'use strict';
const assert = require('node:assert/strict');
const { page, settle, test } = require('./harness');

// Our Show 23 tile beside a made-up outside game (docs/outside-games.md).
const show23 = {
    key: 'show23', displayName: 'MLB The Show 23', state: 'setUp', art: { card: '', banner: '' }, features: {},
    commands: { status: 'get-show23', playStatus: 'get-play' }
};
const outside = {
    key: 'fixture16', displayName: 'Fixture Baseball 16', titleId: 'TEST00016', playableVersion: '01.00', updateVersion: '',
    art: { card: '', banner: '', thumb: '' }, features: {}, state: 'notSetUp',
    outside: { author: 'Example Author', repo: 'example-owner/example-game' }
};
const idle = { game: 'fixture16', installed: '', previous: '', withdrawn: false, work: 'idle', error: '', offline: false, done: 0, total: 0,
    speed: 0, list: 'notAsked', latest: '', size: 0, needsLauncher: '', needsVersion: '' };

function open({ games = [show23, outside], status = idle, after = {}, choice = 1 } = {}) {
    const requests = [];
    const questions = [];
    let now = { ...idle, ...status }, language = 'en';
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/mods-view.js', 'app/launcher-update.js', 'app/outside-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            if (after[command]) now = { ...now, ...after[command] };
            if (command === 'save-setting' && payload?.key === 'language') language = payload.value;
            return { 'get-settings': { language, channel: 'stable' }, 'get-launcher-update': { enabled: false }, 'get-games': games,
                'get-show23': { ready: true, setUp: true, version: '1.00', folder: 'Q:\\Fixture' }, 'get-play': { phase: 'idle' },
                'get-outside': now, 'check-outside': true, 'download-outside': true, 'restore-outside': true, 'cancel-outside': true,
                'open-outside-page': true, 'save-setting': true }[command] ?? null;
        } }
    });
    view.window.showMessageBox = async (title, body, buttons) => { questions.push({ title, body, buttons }); return choice; };
    const id = name => view.document.getElementById(name);
    return { ...view, id, requests, questions, after, sent: command => requests.filter(item => item.command === command),
        set: next => { now = { ...now, ...next }; } };
}

async function show(view) {
    await settle();
    view.id('fixture16').click();
    await settle();
}

test('outside games: without any, the list and Home are as before and nothing is asked', async () => {
    const view = open({ games: [show23] });
    await settle();
    assert.equal(view.document.querySelectorAll('.nav-game').length, 1);
    assert.equal(view.id('outside-page').hidden, true);
    assert.equal(view.requests.some(item => item.command.includes('outside')), false);
});

test('outside games: the list and the page name the author, and our games stay separate', async () => {
    const view = open({ after: { 'check-outside': { list: 'available', latest: '0.5.0', size: 84100432 } } });
    await settle();
    assert.equal(view.id('home-hero').hidden, false);
    assert.match(view.id('fixture16').textContent, /by Example Author/);
    assert.equal(view.sent('get-outside').length, 0, 'nothing is asked before the page is opened');
    view.id('fixture16').click();
    await settle();
    assert.equal(view.id('outside-page').hidden, false);
    assert.equal(view.id('game-page').hidden, true);
    assert.equal(view.id('fixture16').getAttribute('aria-current'), 'page');
    assert.equal(view.id('show23').getAttribute('aria-current'), null);
    assert.match(view.id('outside-credit').textContent, /Made and supported by Example Author, not by The Show PC/);
    assert.match(view.id('outside-copy').textContent, /TEST00016.*01\.00/);
    assert.match(view.id('outside-status').textContent, /Version 0\.5\.0 is ready to download \(84/);
    assert.equal(view.sent('check-outside').length, 1);
    view.id('show23').click();
    await settle();
    assert.equal(view.id('outside-page').hidden, true);
    assert.equal(view.id('game-page').hidden, false);
    view.id('fixture16').click();
    await settle();
    assert.equal(view.sent('check-outside').length, 1, 'the list is asked once per run without a click');
});

test('outside games: the first download asks first and names exactly the shown version', async () => {
    const offered = { list: 'available', latest: '0.5.0', size: 1e7 };
    const refused = open({ status: offered, choice: 0 });
    await show(refused);
    refused.id('outside-download').click();
    await settle();
    assert.equal(refused.questions.length, 1);
    assert.match(refused.questions[0].body, /made by Example Author, not by us/);
    assert.equal(refused.sent('download-outside').length, 0);

    const view = open({ status: offered });
    await show(view);
    view.id('outside-download').click();
    await settle();
    assert.deepEqual({ ...view.sent('download-outside')[0].payload }, { game: 'fixture16', version: '0.5.0' });

    const update = open({ status: { ...offered, installed: '0.4.0' } });
    await show(update);
    assert.equal(update.id('outside-download').textContent, 'Update to 0.5.0');
    update.id('outside-download').click();
    await settle();
    assert.equal(update.questions.length, 0);
    assert.equal(update.sent('download-outside').length, 1);
});

test('outside games: an unreadable list offers nothing and keeps the installed version', async () => {
    const view = open({ status: { installed: '0.4.0' }, after: { 'check-outside': { list: 'unavailable', error: 'list' } } });
    await show(view);
    assert.equal(view.id('outside-download').hidden, true);
    assert.equal(view.id('outside-error').textContent, "We couldn't read our list of checked versions, so there's nothing new to offer. Try again later. An installed version still works.");
    assert.equal(view.id('outside-version').textContent, 'Version 0.4.0 installed');
});

test('outside games: the author line in the list follows a change of language', async () => {
    const view = open();
    await settle();
    const line = view.id('fixture16').querySelector('.nav-outside');
    assert.equal(line.textContent, 'by Example Author');
    view.id('language').value = 'es';
    view.id('language').dispatchEvent(new view.window.Event('change'));
    await settle();
    assert.equal(line.textContent, 'de Example Author');
});

test('outside games: the list and the page show the console the game brings along', async () => {
    const view = open({ games: [show23, { ...outside, console: 'PS3' }], status: {} });
    await show(view);
    const tag = view.id(outside.key).querySelector('.console-tag');
    assert.equal(tag.textContent, 'PS3');
    assert.equal(tag.hidden, false);
    assert.equal(view.id('outside-console').textContent, 'PS3');
    assert.equal(view.id('outside-console').hidden, false);
});

test('outside games: one panel says who makes the port, and its star line opens the author\u2019s project', async () => {
    const view = open({ games: [show23, { ...outside, ownAboutPanel: true }], status: { installed: '0.4.0' } });
    await show(view);
    assert.equal(view.id('about-port').hidden, true);
    assert.equal(view.id('outside-about-title').textContent, 'About this port');
    const line = view.id('outside-star');
    assert.match(line.textContent, /Enjoying it\? A star helps other players find it\..*Star it on GitHub/);
    const link = line.querySelector('button');
    link.click();
    await settle();
    assert.deepEqual({ ...view.sent('open-outside-page').at(-1).payload }, { game: 'fixture16', page: 'project' });
    await view.window.OutsideView.refresh();
    assert.equal(line.querySelector('button'), link, 'painting the page again keeps the link');
    view.window.LauncherI18n.setLanguage('es');
    view.window.LauncherI18n.applyStaticTranslations();
    view.window.OutsideView.render();
    assert.doesNotMatch(line.textContent, /Star it/);
    view.set({ offline: true });
    await view.window.OutsideView.refresh();
    assert.equal(line.hidden, true, 'offline the link would do nothing');
});

test('outside games: the page says where the saves are when they go with the launcher', async () => {
    const beside = open({ status: { installed: '0.4.0', savesWithLauncher: true } });
    await show(beside);
    assert.equal(beside.id('outside-saves-place').textContent, "Your saves are in the launcher's folder. Copy them before you delete or uninstall the launcher.");
    const elsewhere = open({ status: { installed: '0.4.0', savesWithLauncher: false } });
    await show(elsewhere);
    assert.equal(elsewhere.id('outside-saves-place').hidden, true);
});

test('outside games: without the list, nothing damaged or withdrawn is said to work', async () => {
    const after = { 'check-outside': { list: 'unavailable', error: 'list' } };
    const damaged = open({ status: { installed: '0.4.0', damaged: true }, after });
    await show(damaged);
    assert.match(damaged.id('outside-error').textContent, /files are damaged or missing.*can't be repaired right now/);
    const foreign = open({ status: { installed: '0.4.0', damaged: true, playEnd: 'extra', playFound: 'dxgi.dll' }, after });
    await show(foreign);
    assert.match(foreign.id('outside-error').textContent, /dxgi\.dll/);
    const nothing = open({ status: {}, after });
    await show(nothing);
    assert.match(nothing.id('outside-error').textContent, /Try again later\.$/);
    const withdrawn = open({ status: { installed: '0.4.0', withdrawn: true }, after });
    await show(withdrawn);
    assert.match(withdrawn.id('outside-error').textContent, /Try again later\.$/);
    // The version before was withdrawn, too: nothing to go back to.
    const both = open({ status: { installed: '0.5.0', withdrawn: true, list: 'notOffered', previous: '0.4.0', previousWithdrawn: true } });
    await show(both);
    assert.match(both.id('outside-status').textContent, /There's no other/);
});

test('outside games: a withdrawn version is named, with the way out when there is one', async () => {
    const stuck = open({ status: { installed: '0.5.0', withdrawn: true, list: 'notOffered' } });
    await show(stuck);
    assert.match(stuck.id('outside-status').textContent, /0\.5\.0 turned out to have a problem\. There's no other/);
    const view = open({ status: { installed: '0.5.0', withdrawn: true, list: 'available', latest: '0.4.4', size: 1e7, previous: '0.4.4' } });
    await show(view);
    assert.match(view.id('outside-status').textContent, /We recommend 0\.4\.4/);
    assert.equal(view.id('outside-download').textContent, 'Switch to 0.4.4');
    view.id('outside-restore').click();
    await settle();
    assert.deepEqual({ ...view.sent('restore-outside')[0].payload }, { game: 'fixture16' });

    const broken = open({ status: { installed: '0.4.4', list: 'upToDate', previous: '0.5.0', previousWithdrawn: true } });
    await show(broken);
    assert.equal(broken.id('outside-restore').hidden, true, 'a withdrawn version is never the way back');
});

test('outside games: a download shows its progress and can be cancelled', async () => {
    const view = open({ status: { work: 'downloading', done: 25e6, total: 100e6 } });
    await settle();
    view.id('fixture16').click();
    await view.clock.advance(50);
    assert.equal(view.id('outside-progress').hidden, false);
    assert.equal(view.id('outside-progress').getAttribute('aria-valuenow'), '25');
    assert.equal(view.id('outside-check').disabled, true);
    view.id('outside-cancel').click();
    await view.clock.advance(50);
    assert.equal(view.sent('cancel-outside').length, 1);
    view.set({ work: 'idle', installed: '0.5.0', list: 'upToDate' });
    await view.clock.advance(1000);
    assert.equal(view.id('outside-progress').hidden, true);
    assert.equal(view.id('outside-version').textContent, 'Version 0.5.0 installed');
});

test('outside games: offline asks nobody and hides the links', async () => {
    const view = open({ status: { offline: true, installed: '0.5.0' } });
    await show(view);
    assert.equal(view.sent('check-outside').length, 0);
    assert.equal(view.id('outside-check').hidden, true);
    assert.equal(view.id('outside-project').hidden, true);
    assert.match(view.id('outside-status').textContent, /still works/);
});

test('outside games: the page only names which of the author’s pages to open', async () => {
    const view = open({ status: { list: 'upToDate', installed: '0.5.0' } });
    await show(view);
    view.id('outside-help').click();
    view.id('outside-project').click();
    await settle();
    assert.deepEqual(view.sent('open-outside-page').map(item => ({ ...item.payload })),
        [{ game: 'fixture16', page: 'help' }, { game: 'fixture16', page: 'project' }]);
});

test('outside games: the player’s copy is checked, named and never asked for a key', async () => {
    const view = open({ status: { list: 'upToDate', installed: '0.5.0', folder: '', eboot: '', setUp: false } });
    await show(view);
    assert.equal(/key|\bdkey\b/i.test(view.id('outside-setup').textContent), false);
    view.id('outside-folder').value = ' D:\\Games\\Fixture ';
    view.id('outside-eboot').value = 'D:\\Games\\EBOOT.ELF';
    view.set({ copyProblem: 'otherVersion', copyFound: '01.10' });
    view.id('outside-setup-start').click();
    await settle();
    assert.deepEqual({ ...view.sent('setup-outside')[0].payload },
        { game: 'fixture16', folder: 'D:\\Games\\Fixture', eboot: 'D:\\Games\\EBOOT.ELF' });
    assert.match(view.id('outside-copy-status').textContent, /version 01\.10 of the game\. This program needs version 01\.00/);
    assert.doesNotMatch(view.id('outside-copy-status').textContent, /stays in use/);
    view.set({ setUp: true });
    view.id('outside-setup-start').click();
    await settle();
    assert.match(view.id('outside-copy-status').textContent, /version 01\.10 .*The copy you set up before stays in use/);
    view.set({ copyProblem: '', copyFound: '', setUp: true, folder: 'D:\\Games\\Fixture', eboot: 'D:\\Games\\EBOOT.ELF' });
    view.id('outside-setup-start').click();
    await settle();
    assert.match(view.id('outside-copy-status').textContent, /This copy fits/);
    assert.equal(view.id('outside-folder').value, ' D:\\Games\\Fixture ', 'what the player typed stays');
});

test('outside games: every problem with a copy has its own text in every language', async () => {
    const view = open({ status: { list: 'upToDate' } });
    await settle();
    for (const language of ['en', 'fr', 'es', 'ru']) {
        view.window.LauncherI18n.setLanguage(language);
        const texts = ['folder', 'image', 'encryptedImage', 'noGame', 'damaged', 'otherGame', 'otherVersion', 'incomplete', 'path', 'eboot',
            'ebootEncrypted', 'ebootFormat', 'ebootOther'].map(code => view.window.LauncherI18n.t('outside.copy.' + code));
        assert.equal(new Set(texts).size, 13);
        assert.equal(texts.some(text => text.startsWith('outside.')), false);
    }
});

const ready = { list: 'upToDate', installed: '0.5.0', setUp: true, folder: 'D:\\Games\\Fixture', eboot: 'D:\\Games\\EBOOT.ELF',
    settings: { window: 'window', resolution: '1080p', vsync: 'on', filtering: '8', fastGeometry: 'on' } };

test('outside games: Play needs an installed version and a copy that fits', async () => {
    const without = open({ status: { ...ready, setUp: false } });
    await show(without);
    assert.equal(without.id('outside-play').hidden, false);
    assert.equal(without.id('outside-play').disabled, true);
    const none = open({ status: { ...ready, installed: '' } });
    await show(none);
    assert.equal(none.id('outside-play').hidden, true);

    const view = open({ status: ready });
    await show(view);
    assert.equal(view.id('outside-play').disabled, false);
    view.set({ work: 'playing' });
    view.id('outside-play').click();
    await view.clock.advance(50);
    assert.equal(view.sent('play-outside').length, 1);
    assert.equal(view.id('outside-play').hidden, true);
    assert.equal(view.id('outside-status').textContent, 'The game is running.');
    assert.equal(view.id('outside-set-resolution').disabled, true);
    view.id('outside-stop').click();
    await view.clock.advance(50);
    assert.deepEqual({ ...view.sent('stop-outside')[0].payload }, { game: 'fixture16' });
    view.set({ work: 'idle', playEnd: 'unexpected', exitCode: 3221225477 });
    await view.clock.advance(1000);
    assert.match(view.id('outside-error').textContent, /closed unexpectedly \(code 3221225477\).*send them to Example Author/);
    assert.equal(view.id('outside-stop').hidden, true);
});

test('outside games: a normal end says nothing, and each problem has its own text in every language', async () => {
    const view = open({ status: { ...ready, playEnd: 'finished' } });
    await show(view);
    assert.equal(view.id('outside-error').hidden, true);
    for (const language of ['en', 'fr', 'es', 'ru']) {
        view.window.LauncherI18n.setLanguage(language);
        const texts = ['inUse', 'noAccess', 'library', 'savesBusy', 'unreadable', 'program', 'extra', 'withdrawn', 'savesPath', 'room', 'roomForSaves', 'memory', 'eboot', 'copy', 'unexpected', 'launch', 'files']
            .map(code => view.window.LauncherI18n.t('outside.end.' + code));
        assert.equal(new Set(texts).size, 17);
        assert.equal(texts.some(text => text.startsWith('outside.')), false);
    }
});

test('outside games: a setting is saved by name, and one the program lacks is not shown', async () => {
    const view = open({ status: ready });
    await show(view);
    assert.equal(view.id('outside-set-resolution').value, '1080p');
    assert.equal(view.id('outside-set-frameLimit').closest('.field').hidden, true);
    view.id('outside-set-resolution').value = '4k';
    view.id('outside-set-resolution').dispatchEvent(new view.window.Event('change'));
    await settle();
    assert.deepEqual({ ...view.sent('set-outside')[0].payload }, { game: 'fixture16', name: 'resolution', value: '4k' });
});

test('outside games: the logs of this game are saved from its own page', async () => {
    const view = open({ status: ready });
    await show(view);
    view.id('outside-logs').click();
    view.id('outside-saves').click();
    await settle();
    assert.deepEqual({ ...view.sent('save-support-logs')[0].payload }, { game: 'fixture16' });
    assert.equal(view.sent('open-outside-saves').length, 1);
});

test('outside games: a withdrawn version starts only after a question, every time', async () => {
    const refused = open({ status: { ...ready, withdrawn: true }, choice: 0 });
    await show(refused);
    refused.id('outside-play').click();
    await settle();
    assert.equal(refused.questions.length, 1);
    assert.equal(refused.sent('play-outside').length, 0);

    const view = open({ status: { ...ready, withdrawn: true } });
    await show(view);
    for (let time = 1; time <= 2; time++) {
        view.id('outside-play').click();
        await settle();
        assert.equal(view.questions.length, time);
        assert.deepEqual({ ...view.sent('play-outside')[time - 1].payload }, { game: 'fixture16', accepted: '0.5.0' });
    }
    const normal = open({ status: ready });
    await show(normal);
    normal.id('outside-play').click();
    await settle();
    assert.deepEqual({ ...normal.sent('play-outside')[0].payload }, { game: 'fixture16' });
    assert.equal(normal.questions.length, 0);
});

test('outside games: a foreign file is named, and Repair takes the place of Play', async () => {
    const view = open({ status: { ...ready, damaged: true, playEnd: 'extra', playFound: 'version.dll', latest: '0.5.0', size: 1e7, list: 'available' } });
    await show(view);
    assert.match(view.id('outside-error').textContent, /doesn't belong to it \(version\.dll\)/);
    assert.equal(view.id('outside-download').textContent, 'Repair with 0.5.0');
    assert.equal(view.id('outside-play').disabled, true);
    view.id('outside-download').click();
    await settle();
    assert.deepEqual({ ...view.sent('download-outside')[0].payload }, { game: 'fixture16', version: '0.5.0' });
    assert.equal(view.questions.length, 0);
});

test('outside games: without the right EBOOT.ELF there is a plain sentence, the author’s page and no instructions', async () => {
    for (const problem of ['eboot', 'ebootEncrypted', 'ebootFormat', 'ebootOther']) {
        const view = open({ status: { list: 'upToDate', installed: '0.5.0', copyProblem: problem } });
        await show(view);
        assert.match(view.id('outside-copy-status').textContent, /described on Example Author's project page\.$/);
        assert.equal(view.id('outside-copy-project').hidden, false);
        view.id('outside-copy-project').click();
        await settle();
        assert.deepEqual({ ...view.sent('open-outside-page')[0].payload }, { game: 'fixture16', page: 'project' });
    }
    const other = open({ status: { list: 'upToDate', installed: '0.5.0', copyProblem: 'noGame' } });
    await show(other);
    assert.equal(other.id('outside-copy-project').hidden, true);
    assert.doesNotMatch(other.id('outside-copy-status').textContent, /project page/);
    const offline = open({ status: { offline: true, installed: '0.5.0', copyProblem: 'eboot' } });
    await show(offline);
    assert.equal(offline.id('outside-copy-project').hidden, true);

    // No tool, no key and no step is named, in any language.
    const source = require('fs').readFileSync(require('path').resolve(__dirname, '../../launcher-ui/assets/js/core/i18n.js'), 'utf8')
        .replace(/\r\n/g, '\n');
    const blocks = source.split(/^            "outside": \{$/m).slice(1).map(text => text.split(/^            \},?$/m)[0]);
    assert.equal(blocks.length, 4);
    for (const block of blocks) assert.doesNotMatch(block, /rpcs3|\bdkey\b|disc key|\bkeys?\b|\bclé|\bclave|(?<![а-яё])ключ|firmware|dumper/i);
});

test('outside games: a withdrawal noticed only at Play is asked about before anything starts', async () => {
    const view = open({ status: ready, after: { 'play-outside': { withdrawn: true, playEnd: 'withdrawn' } } });
    await show(view);
    view.id('outside-play').click();
    await settle();
    assert.equal(view.questions.length, 1);
    assert.deepEqual(view.sent('play-outside').map(item => ({ ...item.payload })),
        [{ game: 'fixture16' }, { game: 'fixture16', accepted: '0.5.0' }]);

    const refused = open({ status: ready, after: { 'play-outside': { withdrawn: true, playEnd: 'withdrawn' } }, choice: 0 });
    await show(refused);
    refused.id('outside-play').click();
    await settle();
    assert.equal(refused.sent('play-outside').length, 1);

    const unknown = open({ status: { ...ready, work: 'playing', unchecked: true } });
    await settle();
    unknown.id('fixture16').click();
    await unknown.clock.advance(50);
    assert.match(unknown.id('outside-status').textContent, /running\. We couldn't check/);
});

test('outside games: a file that is only busy leads to another try, not to a download', async () => {
    const view = open({ status: { ...ready, playEnd: 'unreadable', playFound: 'Example.exe' } });
    await show(view);
    assert.match(view.id('outside-error').textContent, /can't be read right now \(Example\.exe\).*try again/);
    assert.equal(view.id('outside-play').disabled, false);
    assert.equal(view.id('outside-download').hidden, true);
});

test('outside games: a save in use is not called a program file', async () => {
    const view = open({ status: { ...ready, playEnd: 'savesBusy', playFound: 'my-save.dat' } });
    await show(view);
    const text = view.id('outside-error').textContent;
    assert.match(text, /in the saves folder can't be read right now \(my-save\.dat\).*try again/);
    assert.doesNotMatch(text, /program file|remove|repair/i);
    assert.equal(view.id('outside-play').disabled, false);
});

test('outside games: opening the page looks at a damaged program again', async () => {
    const view = open({ status: { ...ready, damaged: true, latest: '0.5.0', playEnd: 'extra', playFound: 'version.dll' } });
    await show(view);
    assert.equal(view.sent('check-outside').length, 1);
    assert.equal(view.id('outside-play').disabled, true);
    view.id('show23').click();
    await settle();
    // Meanwhile the player removed the file, and this look finds that out.
    view.after['check-outside'] = { damaged: false, latest: '', playEnd: '', list: 'upToDate' };
    view.id('fixture16').click();
    await settle();
    assert.equal(view.sent('check-outside').length, 2);
    assert.equal(view.id('outside-play').disabled, false);
    assert.equal(view.id('outside-download').hidden, true);
    assert.equal(view.id('outside-error').hidden, true);
    view.id('show23').click();
    await settle();
    view.id('fixture16').click();
    await settle();
    assert.equal(view.sent('check-outside').length, 2, 'a program without damage is not looked at again');
});

test('outside games: another title on the box is named in one small line', async () => {
    const renamed = { ...outside, outside: { ...outside.outside, original: 'Baseball 16: The Fixture' } };
    const view = open({ games: [show23, renamed] });
    await show(view);
    assert.equal(view.id('outside-title').textContent, 'Fixture Baseball 16');
    assert.equal(view.id('outside-original').textContent, 'Original title: Baseball 16: The Fixture');
    const same = open();
    await show(same);
    assert.equal(same.id('outside-original').hidden, true);
});

test('outside games: a tile shows its art, and letters when there is none', async () => {
    const drawn = { ...outside, art: { card: 'fixture16-card.png', banner: '', thumb: 'fixture16-thumb.png' } };
    const view = open({ games: [show23, drawn] });
    await show(view);
    const thumb = view.id('fixture16').querySelector('.nav-thumb');
    assert.equal(thumb.getAttribute('src'), './assets/img/fixture16-thumb.png');
    assert.equal(thumb.getAttribute('srcset'), './assets/img/fixture16-thumb-2x.png 2x');
    assert.equal(view.id('outside-card').getAttribute('src'), './assets/img/fixture16-card.png');
    assert.equal(view.id('outside-card').hidden, false);
    assert.equal(view.id('outside-art').hidden, true);
    const plain = open();
    await show(plain);
    assert.equal(plain.id('fixture16').querySelector('.nav-thumb').textContent, 'M16');
    assert.equal(plain.id('outside-card').hidden, true);
    assert.equal(plain.id('outside-art').hidden, false);
});

test('outside games: the list follows the years, and Home still opens with our first game', async () => {
    const named = (key, displayName, more = {}) => ({ ...outside, key, displayName, ...more });
    const show24 = { ...show23, key: 'show24', displayName: 'MLB The Show 24' };
    const view = open({ games: [show23, show24, named('later25', 'Fixture Baseball 25'), named('early15', 'Fixture Baseball 15'),
        named('same23', 'Fixture Baseball 23'), named('early16', 'Fixture Baseball 16')] });
    await settle();
    const keys = [...view.document.querySelectorAll('.nav-game')].map(button => button.id);
    assert.deepEqual([...keys], ['early15', 'early16', 'show23', 'same23', 'show24', 'later25']);
    assert.equal(view.id('home-hero').hidden, false);
    assert.equal(view.id('show23').getAttribute('aria-current'), 'page');
});

test('outside games: the long copying at the first start is announced, shown and not stopped by accident', async () => {
    const data = { ...ready, dataTotal: 10158461400, dataDone: 0, dataCopying: false };
    const view = open({ status: data, choice: 0 });
    await show(view);
    assert.match(view.id('outside-first-start').textContent, /first start copies 10\.2 GB/);
    assert.equal(view.id('outside-progress').hidden, true);
    view.set({ work: 'playing', dataDone: 5079230700, dataCopying: true });
    view.id('outside-play').click();
    await view.clock.advance(50);
    assert.match(view.id('outside-status').textContent, /copying its data: 5\.1 GB of 10\.2 GB/);
    assert.equal(view.id('outside-first-start').hidden, true);
    assert.equal(view.id('outside-progress').hidden, false);
    assert.equal(view.id('outside-progress').getAttribute('aria-valuenow'), '50');
    // Stop asks first, and "Keep copying" stops nothing.
    view.id('outside-stop').click();
    await view.clock.advance(50);
    assert.equal(view.questions.length, 1);
    assert.equal(view.sent('stop-outside').length, 0);
    view.set({ dataDone: 10158461400, dataCopying: false });
    await view.clock.advance(1000);
    assert.equal(view.id('outside-status').textContent, 'The game is running.');
    assert.equal(view.id('outside-progress').hidden, true);
    view.id('outside-stop').click();
    await view.clock.advance(50);
    assert.equal(view.questions.length, 1);
    assert.equal(view.sent('stop-outside').length, 1);

    // A copy without these files, or one that is complete, is not mentioned.
    for (const done of [{ dataTotal: 0, dataDone: 0 }, { dataTotal: 5, dataDone: 5 }]) {
        const quiet = open({ status: { ...ready, ...done } });
        await show(quiet);
        assert.equal(quiet.id('outside-first-start').hidden, true);
    }
});

test('outside games: the one-time Discord notice shows after Play until it is dismissed', async () => {
    const view = open({ status: ready, after: { 'save-setting': { discordNotice: false } } });
    await show(view);
    assert.equal(view.id('outside-discord-notice').hidden, true);
    view.set({ work: 'playing', discordNotice: true });
    view.id('outside-play').click();
    await view.clock.advance(50);
    assert.equal(view.id('outside-discord-notice').hidden, false);
    assert.match(view.id('outside-discord-notice').textContent, /Turn it off in Settings/);
    view.id('outside-discord-dismiss').click();
    await view.clock.advance(50);
    assert.deepEqual({ ...view.sent('save-setting').at(-1).payload }, { key: 'discordPresenceNotice', value: 'dismissed' });
    assert.equal(view.id('outside-discord-notice').hidden, true);
});

test('outside games: before the first start the page says what the program adds to the game folder', async () => {
    const ready = { installed: '0.5.2', list: 'upToDate', setUp: true, folder: 'Q:\\Game', eboot: '' };
    const view = open({ status: { ...ready, addsFiles: true } });
    await show(view);
    assert.match(view.id('outside-adds-files').textContent, /adds two small files \(11 MB\) and three empty folders to your game folder\. Nothing that is there changes\./);
    assert.equal(view.id('outside-adds-files').hidden, false);
    // Not while it runs, not without a copy that fits, and not once the files are there.
    for (const status of [{ ...ready, addsFiles: true, work: 'playing' }, { ...ready, addsFiles: true, setUp: false }, { ...ready, addsFiles: false },
        { ...ready, addsFiles: true, installed: '' }]) {
        const quiet = open({ status });
        await show(quiet);
        assert.equal(quiet.id('outside-adds-files').hidden, true);
    }
    // In every language the numbers are the same.
    for (const language of ['en', 'fr', 'es', 'ru']) {
        view.window.LauncherI18n.setLanguage(language);
        assert.match(view.window.LauncherI18n.t('outside.addsFiles'), /11/);
    }
});

test('outside games: a PC that lacks something is told what, instead of a download', async () => {
    const offer = { list: 'available', latest: '0.5.2', size: 84292329 };
    const said = async (lacks, more = {}) => {
        const view = open({ status: { ...offer, lacks, ...more } });
        await show(view);
        return { view, text: view.id('outside-status').textContent, hidden: view.id('outside-download').hidden,
            red: view.id('outside-status').classList.contains('outside-error') };
    };
    for (const [lacks, what] of [[['avx2', 'fma'], 'a processor with AVX2 and FMA'], [['avx2'], 'a processor with AVX2'], [['fma'], 'a processor with FMA'],
        [['directx12'], 'a graphics card with a DirectX 12 driver'],
        [['fma', 'directx12', 'avx2'], 'a processor with AVX2 and FMA and a graphics card with a DirectX 12 driver']]) {
        const page = await said(lacks);
        assert.equal(page.text, `Version 0.5.2 can't run on this PC, because it needs ${what}.`);
        assert.equal(page.hidden, true);
        assert.equal(page.red, true);
        page.view.id('outside-download').click();
        await settle();
        assert.equal(page.view.questions.length + page.view.sent('download-outside').length, 0, 'neither a question nor a download');
    }
    // An installed version stays playable, and a withdrawn one is still named.
    const update = await said(['fma'], { installed: '0.5.1', setUp: true });
    assert.equal(update.view.id('outside-play').disabled, false);
    const withdrawn = await said(['fma'], { installed: '0.5.1', withdrawn: true });
    assert.match(withdrawn.text, /^Version 0\.5\.1 turned out to have a problem\..*Version 0\.5\.2 can't run on this PC/);
    // Nothing missing, or an answer without the field: as before.
    for (const lacks of [[], undefined]) {
        const page = await said(lacks);
        assert.match(page.text, /ready to download/);
        assert.equal(page.hidden, false);
        assert.equal(page.red, false);
    }
    // While something else runs, the line says that and isn't red.
    const busy = await said(['fma'], { installed: '0.5.1', work: 'playing' });
    assert.equal(busy.red, false);
    const { view } = await said(['avx2', 'directx12']);
    for (const language of ['fr', 'es', 'ru']) {
        view.window.LauncherI18n.setLanguage(language);
        view.window.OutsideView.render();
        const text = view.id('outside-status').textContent;
        assert.ok(['0.5.2', 'AVX2', 'DirectX 12'].every(part => text.includes(part)) && !/[{}]|can't/.test(text), text);
    }
});

test('outside games: one field takes a folder or an .iso, each with its own button', async () => {
    const view = open({ status: { installed: '0.8.2', list: 'upToDate', folder: '', eboot: '' } });
    await show(view);
    assert.equal(view.document.querySelectorAll('#outside-setup input').length, 2, 'one field for the copy, one for EBOOT.ELF');
    const picked = [];
    const run = view.window.executeCommand;
    view.window.executeCommand = async (command, payload) => {
        if (!command.startsWith('browse')) return run(command, payload);
        picked.push({ command, payload });
        return command === 'browse-folder' ? 'Q:\\Game' : 'Q:\\Example.iso';
    };
    view.id('outside-folder-pick').click();
    await settle();
    assert.equal(view.id('outside-folder').value, 'Q:\\Game');
    view.id('outside-image-pick').click();
    await settle();
    assert.equal(view.id('outside-folder').value, 'Q:\\Example.iso');
    assert.deepEqual(picked.map(item => item.command), ['browse-folder', 'browse-file']);
    assert.equal(picked[1].payload.filters[0].pattern, '*.iso');
    view.id('outside-setup-start').click();
    await settle();
    assert.equal(view.sent('setup-outside').at(-1).payload.folder, 'Q:\\Example.iso');
});

test('outside games: an .iso says whether it fits, and an unusable one points to the folder', async () => {
    const base = { installed: '0.8.2', list: 'upToDate', folder: 'Q:\\Example.iso', eboot: 'Q:\\EBOOT.ELF' };
    const said = async status => {
        const view = open({ status: { ...base, ...status } });
        await show(view);
        return view.id('outside-copy-status').textContent;
    };
    assert.equal(await said({ setUp: true, image: true }), 'This disc image fits. We only read it; nothing in it was changed.');
    assert.match(await said({ setUp: true, image: false }), /^This copy fits/);
    assert.equal(await said({ copyProblem: 'image' }), "This disc image can't be used here, but the unpacked folder of the same game works.");
    assert.equal(await said({ copyProblem: 'encryptedImage' }), "This disc image is encrypted, so the launcher can't read it. The unpacked folder of the same game works.");
    // The general sentence names no reason, and no sentence says what would open an image, in no language.
    const { window } = open();
    for (const language of ['en', 'fr', 'es', 'ru']) {
        window.LauncherI18n.setLanguage(language);
        assert.doesNotMatch(window.LauncherI18n.t('outside.copy.image'), /encrypt|chiffr|cifrad|шифр/i);
        for (const name of ['image', 'encryptedImage'])
            assert.doesNotMatch(window.LauncherI18n.t('outside.copy.' + name), /decrypt|\bkey|déchiffr|\bclé|descifr|clave|расшифр|ключ/i);
    }
});

test('outside games: other files from the program\'s folder are kept, and the page says where', async () => {
    const view = open({ status: { ...ready, damaged: true, latest: '0.5.0', playEnd: 'extra', playFound: 'vfs/season.sav' } });
    await show(view);
    assert.match(view.id('outside-error').textContent, /vfs\/season\.sav.*Your other files there are kept\./);
    assert.equal(view.id('outside-kept').hidden, true);
    view.set({ damaged: false, latest: '', playEnd: '', kept: 'D:\\Data\\0.5.0.kept-20261226' });
    await view.window.OutsideView.refresh();
    assert.equal(view.id('outside-kept').textContent, "There were other files in the program's folder. Nothing was deleted: you'll find them in D:\\Data\\0.5.0.kept-20261226.");
});

test('outside games: a game that runs without its local server says so, only while it runs', async () => {
    const view = open({ status: { ...ready, work: 'playing', server: 'failed' } });
    await show(view);
    assert.match(view.id('outside-server').textContent, /^Diamond Dynasty couldn't be started this time\. The rest of the game works\./);
    view.set({ server: 'needsFolder' });
    await view.window.OutsideView.refresh();
    assert.equal(view.id('outside-server').textContent, 'Diamond Dynasty only works with the unpacked folder of your game, not with an .iso. The rest of the game works.');
    for (const change of [{ server: 'ready' }, { server: '' }, { server: 'failed', work: 'idle' }]) {
        view.set({ work: 'playing', ...change });
        await view.window.OutsideView.refresh();
        assert.equal(view.id('outside-server').hidden, true, JSON.stringify(change));
    }
});

test('outside games: a version with a local server names its author, and links to the author\'s release', async () => {
    const view = open({ status: { ...ready, hasServer: true, notes: '0.9.0' } });
    await show(view);
    const author = /^PC version by (.+?)\. /.exec(view.id('outside-credit').textContent)[1];
    assert.equal(view.id('outside-has-server').textContent, `With Diamond Dynasty, played alone on this PC. The local server for it is ${author}'s work too.`);
    assert.equal(view.id('outside-release').textContent, "What's new in 0.9.0");
    view.id('outside-release').click();
    await settle();
    assert.equal(view.sent('open-outside-page').at(-1).payload.page, 'release');
    view.set({ hasServer: false, notes: '' });
    await view.window.OutsideView.refresh();
    assert.equal(view.id('outside-has-server').hidden, true);
    assert.equal(view.id('outside-release').hidden, true);
});

const lines = view => ['outside-status', 'outside-first-start', 'outside-error', 'outside-copy-status']
    .map(name => view.id(name)).filter(element => !element.hidden).map(element => element.textContent).join(' | ');
const shown = async status => {
    const view = open({ status });
    await show(view);
    return { view, text: lines(view) };
};

test('outside games: a newer problem is never hidden behind how the last Play ended', async () => {
    const crashed = { ...ready, playEnd: 'unexpected', exitCode: 5 };
    assert.match((await shown(crashed)).text, /closed unexpectedly \(code 5\)/);
    const failed = await shown({ ...crashed, error: 'download' });
    assert.match(failed.text, /The download didn't finish/);
    assert.doesNotMatch(failed.text, /closed unexpectedly/);
    // Repair that didn't work says so, instead of looking like a button that does nothing.
    const repair = await shown({ ...ready, damaged: true, latest: '0.5.0', playEnd: 'program', error: 'space' });
    assert.match(repair.text, /enough free space on the drive where the launcher keeps its data/);
});

test('outside games: a withdrawn version is followed by the real way out', async () => {
    const bad = { ...ready, withdrawn: true };
    const says = async more => (await shown({ ...bad, ...more })).view.id('outside-status').textContent;
    const problem = 'Version 0.5.0 turned out to have a problem.';
    assert.equal(await says({ latest: '0.5.1' }), problem + ' We recommend 0.5.1 instead.');
    assert.match(await says({ list: 'needsLauncher', needsVersion: '0.5.1', needsLauncher: '1.9.20' }), /^Version 0\.5\.0 turned out to have a problem\. Version 0\.5\.1 needs launcher 1\.9\.20/);
    assert.equal(await says({ list: 'notOffered' }), problem + " There's no other version yet.");
    // Not when there is one to go back to, or when nobody could look.
    for (const more of [{ list: 'notOffered', previous: '0.4.9' }, { list: 'unavailable' }, { list: 'notAsked', offline: true }])
        assert.equal(await says(more), problem);
});

test('outside games: Offline mode is called by its name', async () => {
    for (const status of [{ offline: true }, { ...ready, list: 'notAsked', offline: true }]) {
        const { text } = await shown(status);
        assert.match(text, /^Offline mode is on\./);
        assert.doesNotMatch(text, /You're offline|[Cc]onnect to the internet/);
    }
});

test('outside games: after the first download the page says what comes next', async () => {
    const fresh = { installed: '0.5.0', list: 'upToDate', folder: '', eboot: '' };
    assert.match((await shown(fresh)).text, /Next, choose your copy of the game below and check it\. Then you can play\./);
    for (const more of [{ setUp: true, folder: 'Q:\\Game' }, { copyProblem: 'noGame' }, { installed: '' }])
        assert.doesNotMatch((await shown({ ...fresh, ...more })).text, /Next, choose/);
});

test('outside games: Repair is only promised with its button', async () => {
    const broken = { ...ready, damaged: true, playEnd: 'program' };
    const possible = await shown({ ...broken, list: 'available', latest: '0.5.0' });
    assert.match(possible.text, /Repair downloads them again/);
    assert.equal(possible.view.id('outside-download').hidden, false);
    for (const more of [{ list: 'notOffered' }, { list: 'unavailable', error: '' }, { offline: true, list: 'notAsked' }]) {
        const { view, text } = await shown({ ...broken, ...more });
        assert.equal(view.id('outside-download').hidden, true);
        assert.match(text, /can't be repaired right now/);
        assert.doesNotMatch(text, /Repair downloads|still works/);
    }
    assert.match((await shown({ ...broken, playEnd: 'extra', playFound: 'x.dll', list: 'notOffered' })).text, /\(x\.dll\).*Move it somewhere else/);
    // Something the PC lacks stands in the way of the repair, but not of another try.
    const lacks = await shown({ ...broken, list: 'available', latest: '0.5.2', lacks: ['fma'] });
    assert.equal(lacks.view.id('outside-play').disabled, false);
});

test('outside games: before the first byte the page says that it checks', async () => {
    assert.match((await shown({ work: 'downloading', done: 0, total: 0 })).text, /^Checking for a new version/);
    assert.match((await shown({ work: 'downloading', done: 5e6, total: 84e6 })).text, /^Downloading: 5 MB of 84 MB/);
});

test('outside games: opening the page looks again at a copy that had a problem', async () => {
    const view = open({ status: { ...ready, setUp: false, copyProblem: 'folder', list: 'upToDate' } });
    await show(view);
    assert.match(view.id('outside-copy-status').textContent, /can't be opened\. If it's on another drive, connect that drive/);
    const asked = () => view.sent('get-outside').filter(item => item.payload.again).length;
    assert.equal(asked(), 1);
    view.set({ setUp: true, copyProblem: '' }); // the drive is connected now
    view.id('outside-check').click();
    await settle();
    assert.equal(asked(), 2);
    assert.match(view.id('outside-copy-status').textContent, /This copy fits/);
    assert.equal(view.id('outside-play').disabled, false);
});

test('outside games: Stop also asks between the two large files', async () => {
    const between = { ...ready, work: 'playing', dataCopying: false, dataDone: 5e9, dataTotal: 10e9 };
    const { view } = await shown(between);
    view.id('outside-stop').click();
    await settle();
    assert.equal(view.questions.length, 1);
    for (const more of [{ dataDone: 10e9 }, { dataDone: 0 }, { dataTotal: 0, dataDone: 0 }]) {
        const other = await shown({ ...between, ...more });
        other.view.id('outside-stop').click();
        await settle();
        assert.equal(other.view.questions.length, 0);
    }
});

test('outside games: what the player typed for one game is still there after a look at another', async () => {
    const second = { ...outside, key: 'fixture15', displayName: 'Fixture Baseball 15' };
    const view = open({ games: [show23, outside, second], status: { ...ready, folder: 'Q:\\Saved', eboot: 'Q:\\Saved.ELF' } });
    await show(view);
    view.id('outside-folder').value = 'Q:\\Typed.iso';
    view.id('fixture15').click();
    await settle();
    assert.equal(view.id('outside-folder').value, 'Q:\\Saved');
    view.id('fixture16').click();
    await settle();
    assert.equal(view.id('outside-folder').value, 'Q:\\Typed.iso');
});
