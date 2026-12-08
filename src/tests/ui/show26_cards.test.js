const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function openCards(game, language = 'en', progress = () => null) {
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command) {
            if (command === 'fetch-show26-cards' || command === 'get-show26-cards') return progress();
            return ({
                'get-games': [{
                    key: 'show26', displayName: 'MLB The Show 26', features: { preview: true },
                    commands: { status: 'get-show26', cards: 'fetch-show26-cards', cardsStatus: 'get-show26-cards' }
                }],
                'get-settings': { language, playerName: 'Player' },
                'get-show26': game,
                'get-launcher-update': { enabled: false }
            })[command] ?? null;
        } }
    });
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
