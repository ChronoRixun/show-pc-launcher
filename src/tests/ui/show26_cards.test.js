const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function openCards(game, language = 'en', progress = () => null, extra = {}, offline = false) {
    const polls = new Map();
    let excessivePolling;
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command) {
            if (command === 'get-show26-cards' || /^get-show26-card-(check|verify|repair)$/.test(command)) {
                const count = (polls.get(command) || 0) + 1;
                polls.set(command, count);
                if (count > 12) {
                    excessivePolling = command;
                    return {busy: false, result: 'failed'};
                }
            }
            if (Object.hasOwn(extra, command) || command === 'fetch-show26-cards' || command === 'get-show26-cards') {
                const reply = Object.hasOwn(extra, command) ? extra[command]() : progress();
                return reply && typeof reply === 'object' ? {busy: false, ...reply} : reply;
            }
            return ({
                'get-games': [{
                    key: 'show26', displayName: 'MLB The Show 26', features: { preview: true },
                    commands: { status: 'get-show26', cards: 'fetch-show26-cards', cardsStatus: 'get-show26-cards',
                        cancelCards: 'cancel-show26-cards' }
                }],
                'get-settings': { language, playerName: 'Player', offline },
                'get-show26': game,
                'get-launcher-update': { enabled: false }
            })[command] ?? null;
        } }
    });
    const advance = view.clock.advance.bind(view.clock);
    view.clock.advance = async ms => {
        await advance(ms);
        assert.ok(!excessivePolling, `Too many polls for ${excessivePolling}`);
    };
    return { ...view, id: name => view.document.getElementById(name) };
}

for (const [language, imported, checked] of [
    ['en', 'Imported 3,633 cards on 7 Dec 2026 (1 picture)', 'Checked on 7 Dec 2026: up to date'],
    ['fr', '3\u202f633 cartes importées le 7 déc. 2026 (1 image)', 'Vérifié le 7 déc. 2026 : à jour'],
    ['es', 'Se importaron 3633 cartas el 7 dic 2026 (1 imagen)', 'Comprobado el 7 dic 2026: al día'],
    ['ru', 'Импортировано карточек: 3\u00a0633 (7 дек. 2026 г.) (1 изображение)', 'Проверено 7 дек. 2026 г.: всё актуально']
]) {
    test(`show26 Cards shows imported, checked and manifest dates in ${language}`, async () => {
        const report = { cards: 3633, date: '2026-12-08', finished: '2026-12-08T00:15:00Z' };
        const date = new Intl.DateTimeFormat(language === 'en' ? 'en-GB' : language,
            { day: 'numeric', month: 'short', year: 'numeric' }).format(new Date(report.finished));
        const sampleDate = new Intl.DateTimeFormat(language === 'en' ? 'en-GB' : language,
            { day: 'numeric', month: 'short', year: 'numeric', timeZone: 'UTC' }).format(new Date('2026-12-07'));
        for (const changed of [true, false, undefined]) {
            const view = openCards({
                ready: true, setUp: true, cardContent: { catalogue: true, pictures: 1, import: { ...report, changed } }
            }, language);
            await view.clock.advance(0);
            assert.equal(view.id('show26-cards-status').textContent,
                (changed === false ? checked : imported).replace(sampleDate, date));
        }
    });
}

test('show26 Cards refreshes installed and checked dates when the download finishes', async () => {
    const game = { ready: true, setUp: true, cardContent: { catalogue: true, pictures: 8 } };
    let progress;
    const view = openCards(game, 'en', () => progress);
    await view.clock.advance(0);
    const status = view.id('show26-cards-status');
    assert.equal(status.textContent, 'Card data and pictures are ready (8 pictures).');
    for (const [changed, date, text] of [
        [true, '2026-12-07', 'Imported 42 cards on 7 Dec 2026 (9 pictures)'],
        [false, '2026-12-08', 'Checked on 8 Dec 2026: up to date']
    ]) {
        progress = { busy: true };
        view.id('show26-fetch-cards').click();
        await view.clock.advance(0);
        assert.equal(status.hidden, true);
        game.cardContent = { catalogue: true, pictures: 9, import: { cards: 42, date, changed } };
        progress = { busy: false, result: 'complete' };
        await view.clock.advance(250);
        assert.equal(status.textContent, text);
    }
});

function supportedGame(state = 'complete') {
    return { ready: true, setUp: true, cardChecks: true, cardContent: { catalogue: true, pictures: 1, state } };
}

test('show26 Verify works offline and presents names as text with reachable Details', async () => {
    const item = '<b>Fixture</b>';
    const reply = {result: 'checked', check: {list: 'ok', prepared: 'missing',
        pictures: {needed: 1, present: 0, missing: 1, damaged: 0},
        items: [{card: item, state: 'missing'}], items_truncated: true}};
    const game = supportedGame();
    const view = openCards(game, 'en', undefined, {'verify-show26-cards': () => {
        game.cardContent.state = 'incomplete';
        return reply;
    }}, true);
    await view.clock.advance(0);
    assert.equal(view.id('show26-fetch-cards').textContent, 'Update cards');
    assert.equal(view.id('show26-fetch-cards').disabled, true);
    assert.equal(view.id('show26-verify-cards').disabled, false);
    view.id('show26-verify-cards').click();
    await view.clock.advance(0);
    assert.match(view.id('show26-cards-result').textContent, /1 picture is missing/);
    assert.equal(view.id('show26-card-repair').hidden, true);
    assert.equal(view.id('show26-fetch-cards').textContent, 'Update cards');
    assert.equal(view.id('show26-fetch-cards').disabled, true);
    const details = view.id('show26-card-details');
    assert.ok(view.document.activeElement === details, 'Focus moves to Details.');
    details.click();
    assert.equal(details.getAttribute('aria-expanded'), 'true');
    const items = view.id('show26-card-items');
    assert.equal(items.children[0].textContent, item + ' (missing)');
    assert.equal(items.children[0].children.length, 0);
    assert.equal(items.children[1].textContent, 'And more');
});

test('show26 stops a stuck short card check and stops polling malformed status', async () => {
    for (const status of [{busy: true}, {busy: 'invalid'}, {busy: true, canceling: true}]) {
        let cancels = 0;
        const view = openCards(supportedGame(), 'en', undefined, {
            'check-show26-cards': () => ({busy: true}),
            'get-show26-card-check': () => status,
            'cancel-show26-cards': () => { cancels++; return true; }
        });
        await view.clock.advance(0);
        view.id('show26-fetch-cards').click();
        await view.clock.advance(0);
        view.clock.now = 75000;
        for (const timer of view.clock.timers.values()) timer.at = Math.max(timer.at, view.clock.now);
        await view.clock.advance(0);
        assert.equal(cancels, 1);
        assert.equal(view.id('show26-cancel-cards').hidden, true);
        assert.match(view.id('show26-cards-result').textContent,
            status.canceling ? /Card check canceled/ : /site didn’t answer/);
        assert.equal(view.messages.length, 0);
    }
});

test('show26 a valid long Verify stays cancellable while the package is busy', async () => {
    let done = false;
    const view = openCards(supportedGame(), 'en', undefined, {
        'verify-show26-cards': () => ({busy: true}),
        'get-show26-card-verify': () => done ? {result: 'canceled'} : {busy: true}
    });
    await view.clock.advance(0);
    view.id('show26-verify-cards').click();
    await view.clock.advance(0);
    view.clock.now = 700000;
    for (const timer of view.clock.timers.values()) timer.at = Math.max(timer.at, view.clock.now);
    await view.clock.advance(0);
    assert.equal(view.id('show26-cancel-cards').hidden, false);
    done = true;
    await view.clock.advance(250);
    assert.equal(view.id('show26-cancel-cards').hidden, true);
    assert.equal(view.id('show26-cards-result').textContent, 'Card check canceled.');
});

test('show26 update checks first, shows a choice and never starts its download automatically', async () => {
    for (const count of [0, 1, 16]) {
        let fetches = 0;
        const view = openCards(supportedGame('unknown'), 'en', () => { fetches++; }, {
            'check-show26-cards': () => ({busy: true}),
            'get-show26-card-check': () => ({result: 'checked', check: {new_cards: count, local_cards: 2,
                local_list_date: '2026-12-21T09:00:00Z'}})
        });
        view.window.showMessageBox = async (...args) => {
            view.messages.push(args);
            return count ? 1 : 0;
        };
        await view.clock.advance(0);
        view.id('show26-fetch-cards').click();
        await view.clock.advance(0);
        assert.equal(view.id('show26-cards-fallback').textContent, 'Looking for new cards…');
        assert.equal(view.id('show26-cancel-cards').hidden, false);
        await view.clock.advance(250);
        const [, message] = view.messages.at(-1);
        assert.match(message, count ? new RegExp(`^${count} new cards? (is|are) available`) : /^No new cards since/);
        assert.equal(fetches, 0);
    }
});

test('show26 a full-ZIP install can rebuild damaged game copies with Update cards', async () => {
    let updates = 0;
    const view = openCards(supportedGame('incomplete'), 'en', () => {
        updates++;
        return {result: 'complete'};
    }, {'verify-show26-cards': () => ({result: 'checked', canRepair: false, check: {
        list: 'ok', prepared: 'damaged', pictures: {needed: 1, present: 1, missing: 0, damaged: 0}, items: []
    }})});
    await view.clock.advance(0);
    view.id('show26-verify-cards').click();
    await view.clock.advance(0);
    assert.match(view.id('show26-cards-result').textContent, /Update cards rebuilds them/);
    assert.equal(view.id('show26-card-repair').hidden, true);
    assert.ok(!view.id('show26-card-update'), 'There should only be one download action.');
    assert.equal(view.id('show26-fetch-cards').textContent, 'Update cards');
    view.id('show26-fetch-cards').click();
    await view.clock.advance(0);
    assert.equal(updates, 1);
});

test('show26 card check support keeps the import count and date', async () => {
    const game = supportedGame();
    game.cardContent.import = {cards: 3646, date: '2026-12-21', changed: true};
    game.cardContent.pictures = 999;
    const view = openCards(game);
    await view.clock.advance(0);
    assert.equal(view.id('show26-cards-status').textContent, 'Imported 3,646 cards on 21 Dec 2026');
    game.cardContent.import.changed = false;
    view.id('show26').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-cards-status').textContent, 'Checked on 21 Dec 2026: up to date');
});

test('show26 card tasks name the folder with game files in it', async () => {
    const held = {result: 'failed', message: 'Original message', code: 'show26.gameFilesInside', path: 'Q:\\run\\app0\\PS5'};
    // A complete list is checked for new cards first, an incomplete one is downloaded at once.
    for (const [cards, button] of [['complete', 'show26-fetch-cards'], ['incomplete', 'show26-fetch-cards'],
        ['complete', 'show26-verify-cards']]) {
        const view = openCards(supportedGame(cards), 'en', () => held,
            {'check-show26-cards': () => held, 'verify-show26-cards': () => held});
        await view.clock.advance(0);
        view.id(button).click();
        await view.clock.advance(300);
        assert.match(view.id('show26-cards-result').textContent,
            /^This folder should only be a link to your game.*: Q:\\run\\app0\\PS5\. They may be/);
    }
});

test('show26 a download failure still shows its reason and log', async () => {
    const game = supportedGame('incomplete');
    const view = openCards(game, 'en', () => ({result: 'failed', message: 'Fixture failure', log: 'fixture.log'}));
    await view.clock.advance(0);
    view.id('show26-fetch-cards').click();
    await view.clock.advance(0);
    assert.match(view.id('show26-cards-result').textContent, /Fixture failure/);
    assert.equal(view.id('show26-card-log').hidden, false);
});

const listSentence = 'The website sent something else instead of page 3 of its card list. Your current list stays in use.';
for (const [name, message, expected] of [
    ['a plain sentence', 'Prepare failed: ' + listSentence, 'The card download failed. ' + listSentence],
    ['an error number', 'Prepare failed: The website did not send its card list (error 503).',
        'The card download failed. The website did not send its card list (error 503).'],
    ['technical text', 'Prepare failed: invalid catalogue page 3', undefined],
    ['a path', 'Prepare failed: Could not read C:\\Games\\cards.json.', undefined],
    ['an address', 'Prepare failed: No answer from https://example.test/cards.', undefined],
    ['very long text', 'Prepare failed: A' + 'a'.repeat(400) + '.', undefined],
    ['several lines', 'Prepare failed: Line one.\nLine two.', undefined],
    ['no text', undefined, undefined]
]) {
    test(`show26 a failed card list with ${name} shows ${expected ? 'its reason' : 'the general message'}`, async () => {
        const general = 'The card site didn’t answer. Your cards still work. Try again later.';
        // An incomplete list is downloaded at once; a complete one is checked for new cards first.
        for (const [state, commands, wanted] of [
            ['incomplete', {}, expected],
            ['complete', {'check-show26-cards': () => ({result: 'failed', message})},
                expected?.replace('The card download failed.', 'The check didn’t finish.')]
        ]) {
            const view = openCards(supportedGame(state), 'en', () => ({result: 'failed', code: 'listFailed', message}), commands);
            await view.clock.advance(0);
            view.id('show26-fetch-cards').click();
            await view.clock.advance(0);
            assert.equal(view.id('show26-cards-result').textContent, wanted || general, state);
        }
    });
}

test('show26 first download explains its size and a failed list makes no claim about prior cards', async () => {
    const game = supportedGame('unknown');
    game.cardContent = {catalogue: false, pictures: 0, state: 'unknown'};
    const view = openCards(game, 'en', () => ({result: 'failed', code: 'listFailed'}));
    view.window.showMessageBox = async (...args) => {
        view.messages.push(args);
        return 1;
    };
    await view.clock.advance(0);
    view.id('show26-fetch-cards').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-cards-result').textContent, 'The card site didn’t answer. Try again later.');
    const [, notice] = view.messages.at(-1);
    assert.match(notice, /more than 3,000 pictures/);
    assert.match(notice, /can take a long time/);
    assert.doesNotMatch(notice, /\d+ minutes/);
});

for (const [language, title, cards, picture] of [
    ['en', 'All card files are here', 'cards', '1 picture'],
    ['fr', 'Tous les fichiers sont présents', 'cartes', '1 image'],
    ['es', 'Están todos los archivos', 'cartas', '1 imagen'],
    ['ru', 'Все файлы на месте', 'карточки', '1 изображение']
]) {
    test(`show26 Verify formats the package's needed count and date in ${language}`, async () => {
        const date = '2026-12-21T12:00:00Z';
        const total = 1234;
        const view = openCards(supportedGame(), language, undefined, {'verify-show26-cards': () => ({
            result: 'checked', check: {list: 'ok', list_date: date, cards: total, prepared: 'ok',
                pictures: {needed: 1, present: 1, missing: 0, damaged: 0}, items: []}
        })});
        await view.clock.advance(0);
        view.id('show26-verify-cards').click();
        await view.clock.advance(0);
        const result = view.id('show26-cards-result').textContent;
        assert.ok(result.startsWith(title));
        assert.ok(result.includes(new Intl.NumberFormat(language).format(total) + ' ' + cards));
        assert.ok(result.includes(picture));
        assert.ok(result.includes(new Intl.DateTimeFormat(language === 'en' ? 'en-GB' : language,
            {day: 'numeric', month: 'short', year: 'numeric'}).format(new Date(date))));
    });
}

test('show26 a stopped download does not look ready even with a list and a picture', async () => {
    const view = openCards({
        ready: true, setUp: true, cardChecks: true,
        cardContent: { catalogue: true, pictures: 1, state: 'incomplete' }
    });
    await view.clock.advance(0);
    assert.equal(view.id('show26-cards-status').textContent, 'Pictures already here are kept.');
    assert.equal(view.id('show26-fetch-cards').textContent, 'Download special cards');
    assert.equal(view.id('show26-verify-cards').hidden, false);
});
