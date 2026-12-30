const assert = require('node:assert/strict');
const { page, test } = require('./harness');

// The approved texts, word for word. A changed line needs a new yes from the owner.
const approved = {
    en: {
        label: 'Road to the Show tokens', line: 'Joe Random · 26 December, 20:02 · 871 tokens', set: 'Set tokens', undo: 'Undo',
        none: 'Start a career in the game first.',
        ask: 'How many tokens? 0 to 25,000. Spend them in the game under Tools.',
        kept: 'A copy of your career from before is kept. You can set tokens again at any time.',
        save: 'Save', cancel: 'Cancel', number: 'Enter a whole number from 0 to 25,000.',
        undoAsk: 'Go back to your career from 26 December, 20:02? Games played since then are lost.', goBack: 'Go back',
        saved: 'Saved: 25,000 tokens.', undone: 'Your career from 26 December, 20:02 is back.',
        damaged: "This career can't be read. Nothing was changed.",
        unknown: "The launcher doesn't know this game version yet. Nothing was changed.",
        failed: "That didn't work. Nothing was changed.",
        another: 'This save now holds another career, so there is no way back.',
        interrupted: 'The change was interrupted.',
        notice: 'The change to your tokens may have been interrupted.',
        noticeUndo: 'If your career is missing or looks older than it should, choose Undo to go back to your career from 26 December, 20:02.',
        aside: '',
        held: 'Undo isn\'t available right now. Close other programs that use the launcher\'s folder, then open this page again.', missing: 'has a save that is missing now',
        playing: 'Close MLB The Show 26 first, then try again.', space: 'There is not enough free space. Nothing was changed.'
    },
    es: {
        label: 'Tokens de Road to the Show', line: 'Joe Random · 26 de diciembre, 20:02 · 871 tokens', set: 'Cambiar tokens', undo: 'Deshacer',
        none: 'Primero empieza una carrera en el juego.',
        ask: '¿Cuántos tokens? De 0 a 25,000. Gástalos en el juego, en Tools.',
        kept: 'Se guarda una copia de tu carrera de antes. Puedes volver a cambiar los tokens cuando quieras.',
        save: 'Guardar', cancel: 'Cancelar', number: 'Escribe un número entero de 0 a 25,000.',
        undoAsk: '¿Quieres volver a tu carrera del 26 de diciembre, 20:02? Se pierden los partidos jugados desde entonces.', goBack: 'Volver',
        saved: 'Guardado: 25,000 tokens.', undone: 'Tu carrera del 26 de diciembre, 20:02 está de vuelta.',
        damaged: 'No se puede leer esta carrera. No se cambió nada.',
        unknown: 'El iniciador todavía no conoce esta versión del juego. No se cambió nada.',
        failed: 'No funcionó. No se cambió nada.',
        another: 'Esta partida ahora contiene otra carrera, así que ya no se puede volver.',
        interrupted: 'El cambio se interrumpió.',
        notice: 'Es posible que el cambio de tus tokens se haya interrumpido.',
        noticeUndo: 'Si tu carrera falta o parece más antigua de lo que debería, elige Deshacer para volver a tu carrera del 26 de diciembre, 20:02.',
        aside: '',
        held: 'Deshacer no está disponible ahora. Cierra otros programas que usen la carpeta del iniciador y vuelve a abrir esta página.', missing: 'tiene una partida que ahora falta',
        playing: 'Primero cierra MLB The Show 26 y vuelve a intentarlo.', space: 'No hay suficiente espacio libre. No se cambió nada.'
    }
};

const saved = new Date(2026, 11, 26, 20, 2).getTime() / 1000;
const joe = { id: 'CARR0000000000000001', title: 'Joe Random', saved, tokens: 871, state: 'now' };
const info = extra => ({ offered: true, changed: true, asking: false, busy: false, blocked: false, reading: false, playing: false, read: true,
    result: '', careers: [joe], ...extra });
const settle = async (view, ticks = 8) => { for (let i = 0; i < ticks; i++) await view.clock.advance(250); };

async function open(careers, { language = 'en', replies = {}, wait = 8, settings = true } = {}) {
    const requests = [];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            if (command === 'get-show26-careers') return careers(payload);
            if (command in replies) return typeof replies[command] === 'function' ? replies[command](payload) : replies[command];
            return ({
                'get-games': [{ key: 'show26', displayName: 'MLB The Show 26', state: 'setUp',
                    features: { preview: true, runtimeChannel: true }, commands: { status: 'get-show26', play: 'play-show26', playStatus: 'get-show26-play' } }],
                'get-settings': { language, playerName: 'Player' },
                'get-show26': { ready: true, setUp: true },
                'get-show26-play': { phase: 'idle' },
                'get-show26-render-size': { value: 'full', sizes: ['full'] },
                'get-show26-progress': { copies: [], setUp: true, progress: true },
                'get-launcher-update': { enabled: false }
            })[command] ?? null;
        } }
    });
    const boxes = [], toasts = [];
    let answer = 0;
    view.window.showMessageBox = async (title, text, buttons) => { boxes.push({ title, text, buttons }); return answer; };
    view.window.showToast = (text, kind) => toasts.push({ text, kind });
    const id = name => view.document.getElementById(name);
    await settle(view);
    const first = { notice: id('show26-tokens-notice').hidden ? '' : id('show26-tokens-notice-text').textContent,
        undo: !id('show26-tokens-notice').hidden && !id('show26-tokens-notice-undo').hidden };
    if (settings) id('game-settings-open').click();
    await settle(view, wait);
    return { first, ...view, id, boxes, toasts, answer: value => { answer = value; },
        lines: () => [...id('show26-tokens-list').querySelectorAll('.career-line')].map(line => line.querySelector('span').textContent),
        result: () => id('show26-tokens-result').hidden ? '' : id('show26-tokens-result').textContent,
        sent: name => requests.filter(({ command }) => command === name).map(({ payload }) => payload) };
}

test('Tokens (es): a home read cannot leave a clickable Undo while Settings waits for its first reply', async () => {
    const older = { ...joe, notice: true, undo: saved, copy: '1' };
    const reply = info({ careers: [{ ...joe, id: 'other' }, older] });
    let release;
    const pending = new Promise(resolve => { release = resolve; });
    let opening = false;
    const view = await open(() => opening ? pending : reply, { language: 'es', settings: false });
    assert.equal(view.id('show26-tokens-notice-undo').hidden, false);
    opening = true;
    view.id('game-settings-open').click();
    await settle(view, 1);
    const list = view.id('show26-tokens-list');
    const undo = 'show26-career-1-undo';
    // The feature check sees text and tests enabled separately. A hidden ancestor doesn't stop click().
    const button = view.id(undo);
    if (list.textContent.endsWith(approved.es.noticeUndo) && button && !button.disabled) button.click();
    await settle(view, 1);
    assert.deepEqual(view.toasts, [], 'no handler should run against cleared data');
    assert.equal(view.id(undo), null);
    opening = false;
    release(info({ reading: true, careers: reply.careers }));
    await view.clock.advance(0);
    assert.equal(view.id(undo), null, 'a cached reply is not the completed refresh');
    await settle(view, 1);
    view.answer(1);
    view.id(undo).click();
    await settle(view, 1);
    assert.equal(view.boxes[0].text, approved.es.undoAsk);
});

test('Tokens (es): a refresh between pressing and releasing Undo keeps the same target and uses the latest state', async () => {
    const older = { ...joe, notice: true, undo: saved, copy: '1' };
    const other = { ...joe, id: 'other' };
    let reply = info({ careers: [other, older] });
    const view = await open(() => reply, { language: 'es', replies: { 'undo-show26-tokens': false } });
    const undo = 'show26-career-1-undo';
    const pressed = view.id(undo);
    pressed.dispatchEvent(new view.window.MouseEvent('mousedown'));
    reply = info({ reading: true, careers: [other, { ...older }] });
    view.window.dispatchEvent(new view.window.Event('focus'));
    await settle(view, 1);
    assert.ok(view.id(undo) === pressed, 'the same data during a read keeps the button');
    reply = info({ careers: [other, { ...older, state: 'new' }] });
    await settle(view, 1);
    assert.ok(view.id(undo) === pressed, 'a new state alone must not detach the pressed button');
    reply = info({ careers: [{ ...other, tokens: 12 }, { ...older, state: 'new' }] });
    view.window.dispatchEvent(new view.window.Event('focus'));
    await settle(view, 1);
    const released = view.id(undo);
    released.dispatchEvent(new view.window.MouseEvent('mouseup'));
    // The harness has no hit testing. Only the original button can receive this click.
    assert.ok(released === pressed, 'a change in the other row must not detach the pressed button');
    released.click();
    await settle(view, 1);
    assert.equal(view.boxes[0].text, approved.es.undoAsk);
    assert.equal(view.sent('undo-show26-tokens')[0].state, 'new');
});

test('Tokens: a second confirmation during a change gets a busy message', async () => {
    const reply = info({ careers: [{ ...joe, undo: saved, copy: '1' }] });
    let finish, confirm;
    const changing = new Promise(resolve => { finish = resolve; });
    const view = await open(() => reply, { replies: { 'set-show26-tokens': () => changing } });
    view.window.showMessageBox = () => new Promise(resolve => { confirm = resolve; });
    view.id('show26-career-0-undo').click();
    view.id('show26-career-0-set').click();
    view.id('tokens-save').click();
    await settle(view, 1);
    assert.equal(view.id('show26-career-0-undo').disabled, true);
    confirm(0);
    await settle(view, 1);
    assert.equal(view.sent('undo-show26-tokens').length, 0);
    assert.deepEqual(view.toasts, [{ text: view.window.LauncherI18n.t('play.busy'), kind: 'error' }],
        'the second confirmation must not disappear silently');
    finish(true);
    await settle(view, 1);
    assert.equal(view.id('show26-career-0-undo').disabled, false);
});

for (const [language, text] of Object.entries(approved)) {
    test(`Tokens (${language}): the list, the window, saving and going back, word for word`, async () => {
        let now = info(), busy = 0;
        const view = await open(() => busy && busy-- ? { ...now, busy: true, blocked: true } : now, { language, replies: {
            'set-show26-tokens': () => { busy = 3; now = info({ careers: [{ ...joe, tokens: 25000, undo: saved, copy: '000003', state: 'abc' }] }); return true; },
            'undo-show26-tokens': () => { busy = 3; now = info(); return true; }
        } });
        assert.equal(view.id('show26-tokens-row').hidden, false);
        assert.equal(view.id('show26-tokens-label').textContent, text.label);
        assert.deepEqual(view.lines(), [text.line]);
        assert.equal(view.id('show26-career-0-set').textContent, text.set);
        assert.ok(!view.id('show26-career-0-undo'), 'Undo is only there after a change');

        view.id('show26-career-0-set').click();
        await settle(view);
        const dialog = view.id('tokens-dialog');
        assert.equal(dialog.hidden, false);
        for (const [part, expected] of Object.entries({ title: text.set, ask: text.ask, kept: text.kept, save: text.save, cancel: text.cancel }))
            assert.equal(view.id('tokens-' + part).textContent, expected);
        assert.equal(view.id('tokens-number').value, '25,000');
        view.id('tokens-save').click();
        await settle(view, 1);
        assert.equal(dialog.hidden, true);
        assert.equal(view.id('show26-career-0-set').disabled, true);
        await settle(view);
        assert.equal(JSON.stringify(view.sent('set-show26-tokens')), JSON.stringify([{ id: joe.id, state: 'now', tokens: '25000' }]));
        assert.equal(view.result(), text.saved);
        assert.deepEqual(view.toasts, [{ text: text.saved, kind: 'success' }]);
        assert.deepEqual(view.lines(), [text.line.replace('871', '25,000')]);
        assert.equal(view.id('show26-career-0-set').disabled, false);

        const undo = view.id('show26-career-0-undo');
        assert.equal(undo.textContent, text.undo);
        view.answer(1); // Cancel
        undo.click();
        await settle(view);
        assert.equal(view.boxes[0].title, text.undo);
        assert.equal(view.boxes[0].text, [text.undoAsk, text.aside].filter(Boolean).join('\n'));
        assert.equal(view.boxes[0].buttons[0], text.goBack);
        assert.equal(view.boxes[0].buttons[1].label, text.cancel);
        assert.equal(view.boxes[0].buttons[1].focus, true); // games can be lost: Enter alone changes nothing
        assert.equal(view.result(), '', 'the answer from before is gone');
        assert.equal(view.sent('undo-show26-tokens').length, 0);
        view.answer(0);
        undo.click();
        await settle(view);
        assert.equal(JSON.stringify(view.sent('undo-show26-tokens')), JSON.stringify([{ id: joe.id, state: 'abc', copy: '000003' }]));
        assert.equal(view.result(), text.undone);
        assert.deepEqual(view.lines(), [text.line]);
        assert.ok(!view.id('show26-career-0-undo'));
    });

    test(`Tokens (${language}): every short answer, word for word`, async () => {
        for (const problem of ['damaged', 'unknown', 'failed', 'another', 'playing', 'space', 'number', 'something new']) {
            let result = '';
            const view = await open(() => info({ careers: [{ ...joe, undo: saved }], result }), { language, replies: {
                'undo-show26-tokens': () => { result = problem; return true; } } });
            view.id('show26-career-0-undo').click();
            await settle(view);
            assert.equal(view.result(), text[problem] || text.failed, problem);
            assert.deepEqual(view.toasts, [{ text: text[problem] || text.failed, kind: 'error' }]);
        }
        const none = await open(() => info({ careers: [] }), { language });
        assert.equal(none.id('show26-tokens-list').textContent, text.none);
    });
}

test('Tokens: only whole numbers from 0 to 25,000 are saved', async () => {
    const view = await open(() => info(), { replies: { 'set-show26-tokens': true } });
    const ask = async value => {
        if (view.id('tokens-dialog').hidden) { view.id('show26-career-0-set').click(); await settle(view, 1); }
        view.id('tokens-number').value = value;
        view.id('tokens-save').click();
        await settle(view);
    };
    for (const value of ['', ' ', '-1', '25001', '25,001', '25.001', '2.5', '2,5', '1e3', 'x', '99999999', '1,000,000', '0x10']) {
        await ask(value);
        assert.equal(view.id('tokens-dialog').hidden, false, value);
        assert.equal(view.id('tokens-error').hidden, false, value);
        assert.equal(view.id('tokens-error').textContent, approved.en.number);
    }
    assert.equal(view.sent('set-show26-tokens').length, 0);
    for (const value of ['0', ' 500 ', '25000', '25,000', '25.000', '25 000', '25\u202f000']) {
        await ask(value);
        assert.equal(view.id('tokens-dialog').hidden, true, value);
    }
    assert.deepEqual(view.sent('set-show26-tokens').map(({ tokens }) => tokens), ['0', '500', '25000', '25000', '25000', '25000', '25000']);
    // Cancel changes nothing, and the next window starts with the usual number and no error.
    await ask('x');
    view.id('tokens-cancel').click();
    await settle(view);
    view.id('show26-career-0-set').click();
    await settle(view, 1);
    assert.equal(view.id('tokens-number').value, '25,000');
    assert.equal(view.id('tokens-error').hidden, true);
    view.id('tokens-number').dispatchEvent(new view.window.KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    await settle(view);
    assert.equal(view.id('tokens-dialog').hidden, true);
    assert.equal(view.sent('set-show26-tokens').length, 7);
});

test('Tokens: several careers in their order, a damaged one says so and nothing is sent', async () => {
    const view = await open(() => info({ careers: [
        { id: 'A', title: 'One', saved, tokens: 40000 }, { id: 'B', title: 'Two', saved: saved - 86400, problem: 'damaged' },
        { id: 'C', title: 'Three', saved: saved - 2 * 86400, problem: 'unknown' }, { id: 'D', title: '<b>Four</b>', saved: saved - 3 * 86400, tokens: 0, undo: saved, copy: '000001', state: 'd' }] }),
    { replies: { 'set-show26-tokens': true, 'undo-show26-tokens': true } });
    assert.deepEqual(view.lines(), ['One · 26 December, 20:02 · 40,000 tokens', 'Two · 25 December, 20:02', 'Three · 24 December, 20:02',
        '<b>Four</b> · 23 December, 20:02 · 0 tokens']);
    view.id('show26-career-1-set').click();
    await settle(view);
    assert.equal(view.result(), approved.en.damaged);
    view.id('show26-career-2-set').click();
    await settle(view);
    assert.equal(view.result(), approved.en.unknown);
    assert.equal(view.id('tokens-dialog').hidden, true);
    assert.equal(view.sent('set-show26-tokens').length, 0);
    view.id('show26-career-3-undo').click();
    await settle(view);
    assert.equal(JSON.stringify(view.sent('undo-show26-tokens')), JSON.stringify([{ id: 'D', state: 'd', copy: '000001' }]));
});

for (const [language, text] of Object.entries(approved)) {
    test(`Tokens (${language}): an interrupted change is said on the game's page and in the list, with approved words, until it is decided`, async () => {
        const both = text.notice + ' ' + text.noticeUndo;
        const question = [text.undoAsk, text.aside].filter(Boolean).join('\n');
        const cut = { ...joe, saved: saved - 86400, undo: saved, copy: '000001', state: 'x', notice: true };
        let now = info({ careers: [cut] });
        const view = await open(() => now, { language, settings: false, replies: { 'undo-show26-tokens': () => { now = info(); return true; } } });
        assert.deepEqual(view.first, { notice: both, undo: true });
        assert.equal(view.id('play').disabled, false, 'Play is not blocked');
        view.id('show26-tokens-notice-undo').click(); // the same question as in the list
        await settle(view);
        assert.equal(view.boxes[0].text, question);
        assert.equal(JSON.stringify(view.sent('undo-show26-tokens')), JSON.stringify([{ id: joe.id, state: 'x', copy: '000001' }]));
        assert.equal(view.id('show26-tokens-notice').hidden, true);
        assert.deepEqual(view.toasts, [{ text: text.undone, kind: 'success' }]);

        // The list names what is in the place now; nothing there: the kept career, and that it is missing.
        const list = await open(() => info({ careers: [cut] }), { language });
        assert.ok(list.id('show26-tokens-list').textContent.endsWith(both));
        assert.ok(list.lines()[0].endsWith(text.line.split(' · ')[2]));
        const empty = { id: joe.id, title: 'Joe Random', saved, problem: 'damaged', state: 'empty', missing: true, notice: true };
        const gone = await open(() => info({ careers: [{ ...empty, undo: saved, copy: '000001' }] }), { language });
        assert.deepEqual(gone.lines(), [text.line.replace(/[^·]*$/, ' ' + text.missing)]);
        gone.id('show26-career-0-undo').click();
        await settle(gone);
        assert.equal(gone.boxes[0].text, text.undoAsk, 'nothing lies there that could be put aside');
        assert.ok(gone.id('show26-career-0-undo') && !gone.id('show26-career-0-set'), 'nothing to set tokens in');

        // Undo is promised only where it is offered.
        const lost = await open(() => info({ careers: [empty] }), { language });
        assert.deepEqual(lost.first, { notice: text.notice, undo: false });
        assert.ok(lost.id('show26-tokens-list').textContent.endsWith(text.missing + text.notice));
        assert.ok(!lost.id('show26-career-0-undo'));
        const other = await open(() => info({ careers: [{ ...joe, another: true }] }), { language });
        assert.deepEqual(other.first, { notice: '', undo: false });
        assert.ok(other.id('show26-tokens-list').textContent.endsWith(text.another));
        assert.ok(!other.id('show26-career-0-undo') && other.id('show26-career-0-set'));

        // It is offered without the package's own save protection too, and then only that.
        const old = await open(() => info({ offered: false, careers: [cut, { ...joe, id: 'B' }] }), { language });
        assert.equal(old.lines().length, 1);
        assert.ok(old.id('show26-career-0-undo') && !old.id('show26-career-0-set'));

        // A change that moved something and isn't in order: neither "saved" nor "nothing was changed", but the notice.
        let after = info();
        const half = await open(() => after, { language, replies: { 'set-show26-tokens': () => { after = info({ careers: [cut], result: 'interrupted' }); return true; } } });
        half.id('show26-career-0-set').click();
        await settle(half, 1);
        half.id('tokens-save').click();
        await settle(half);
        assert.deepEqual([half.result(), half.toasts.length], ['', 0]);
        assert.ok(half.id('show26-tokens-list').textContent.endsWith(both));
    });
}

// Answers of a running launcher (check_features.py records and compares them), the times moved to this evening.
const real = JSON.parse(require('node:fs').readFileSync(require('node:path').join(__dirname, '../fixtures/show26_careers/replies.json'), 'utf8'));
const recorded = (name, extra) => ({ ...real[name], ...extra, careers: real[name].careers.map(career => ({ ...career, ...(career.saved === undefined ? {} : { saved: career.saved + saved }),
    ...(career.undo === undefined ? {} : { undo: career.undo + saved }) })) });

test('Tokens, real answers: a career that is gone after a finished change keeps its way back, also without Set', async () => {
    for (const offered of [true, false]) {
        const view = await open(() => recorded('missing', { offered }));
        assert.deepEqual(view.lines(), ['Joe Random, Catcher, Spring Game 2 · 26 December, 20:02 · ' + approved.en.missing]);
        assert.ok(view.id('show26-career-0-undo') && !view.id('show26-career-0-set'));
        assert.deepEqual(view.first, { notice: '', undo: false });
        assert.equal(view.id('show26-tokens-list').querySelectorAll('.set-help').length, 0, 'no notice: the change was finished');
        const finished = await open(() => recorded('finished', { offered }));
        assert.ok(finished.id('show26-career-0-undo') && !!finished.id('show26-career-0-set') === offered);
    }
});

test('Tokens, real answers: no Undo over another career, and the reason beside it', async () => {
    const view = await open(() => recorded('another'));
    assert.ok(!view.id('show26-career-0-undo') && view.id('show26-career-0-set'));
    assert.ok(view.id('show26-tokens-list').textContent.endsWith(approved.en.another));
});

test('Tokens, real answers: a list that could not be read again offers nothing, and the window asks again when it gets the focus', async () => {
    let now = recorded('later');
    const view = await open(() => now);
    assert.ok(view.id('show26-career-0-undo'));
    now = recorded('unread');
    view.window.dispatchEvent(new view.window.Event('focus'));
    await settle(view);
    assert.deepEqual(view.lines(), ['Joe Random, Catcher, Spring Game 9'], 'nothing is claimed that may no longer be right');
    assert.ok(!view.id('show26-career-0-undo'));
    view.id('show26-career-0-set').click();
    await settle(view);
    assert.equal(view.result(), approved.en.playing);
    // A slot that was missing may be there again: another launcher has put it back.
    now = recorded('missing');
    const gone = await open(() => now);
    assert.ok(gone.lines()[0].endsWith(approved.en.missing));
    now = { ...recorded('unread'), careers: [{ id: real.missing.careers[0].id, title: 'Joe Random' }] };
    gone.window.dispatchEvent(new gone.window.Event('focus'));
    await settle(gone);
    assert.deepEqual(gone.lines(), ['Joe Random']);
    // On the game's page as well: the notice goes and comes with what is really known.
    const cut = { ...joe, undo: saved, copy: '1', notice: true };
    now = info({ careers: [cut] });
    const page = await open(() => now, { settings: false });
    assert.equal(page.id('show26-tokens-notice').hidden, false);
    now = info({ playing: true });
    page.window.dispatchEvent(new page.window.Event('focus'));
    await settle(page);
    assert.equal(page.id('show26-tokens-notice').hidden, true);
});

test('Tokens: without an answer the page never says that nothing was changed', async () => {
    // The click has worked, but its answer or the next one got lost: the state is read again, and that is shown.
    for (const lost of ['click', 'status', 'all']) {
        let clicked = false, asked = 0;
        const view = await open(() => {
            if (clicked && (lost === 'all' ? asked++ < 14 : lost === 'status' && asked++ < 2)) throw new Error('no answer');
            return info({ careers: [{ ...joe, tokens: clicked ? 5 : 871 }] });
        }, { replies: { 'set-show26-tokens': () => { clicked = true; if (lost === 'click') throw new Error('no answer'); return true; } } });
        view.id('show26-career-0-set').click();
        await settle(view, 1);
        view.id('tokens-save').click();
        await settle(view, 60);
        assert.equal(view.result(), lost === 'status' ? approved.en.saved : 'Error', lost);
        assert.deepEqual(view.lines(), ['Joe Random · 26 December, 20:02 · 5 tokens'], lost);
        assert.equal(view.id('show26-career-0-set').disabled, false);
    }
});

test('Tokens: a held copy says so beside the career, and an interrupted "Put it back" beside the button', async () => {
    const held = await open(() => info({ careers: [{ ...joe, held: true }] }));
    assert.ok(held.id('show26-tokens-list').textContent.endsWith(approved.en.held) && !held.id('show26-career-0-undo'));
    let result = '';
    const view = await open(() => info({ result, careers: result ? [] : [joe] }), { replies: { 'set-show26-tokens': () => { result = 'put-back'; return true; } } });
    view.id('show26-career-0-set').click();
    await settle(view, 1);
    view.id('tokens-save').click();
    await settle(view);
    assert.equal(view.result(), approved.en.interrupted);
    assert.equal(view.id('show26-tokens-list').textContent, approved.en.none);
});

test('Tokens: a "Put it back" that could not be tidied up is not said to be over', async () => {
    let result = '';
    const view = await open(() => info({ result }), { replies: { 'set-show26-tokens': () => { result = 'error'; return true; } } });
    view.id('show26-career-0-set').click();
    await settle(view, 1);
    view.id('tokens-save').click();
    await settle(view);
    assert.equal(view.result(), 'Error');
});

test('Tokens: while the game is open nothing is started, and afterwards the page looks again', async () => {
    let reply = info({ playing: true, blocked: true, read: false, careers: [] });
    const view = await open(() => reply);
    assert.equal(view.id('show26-tokens-list').textContent, approved.en.playing);
    reply = info({ playing: true, blocked: true });
    await settle(view, 12);
    assert.deepEqual(view.lines(), [approved.en.line]);
    view.id('show26-career-0-set').click();
    await settle(view);
    assert.equal(view.result(), approved.en.playing);
    assert.equal(view.sent('set-show26-tokens').length, 0);
    reply = info({ careers: [{ ...joe, tokens: 12 }] });
    await settle(view, 12);
    assert.deepEqual(view.lines(), ['Joe Random · 26 December, 20:02 · 12 tokens']);
    const asked = view.sent('get-show26-careers').length;
    await settle(view, 40);
    assert.equal(view.sent('get-show26-careers').length, asked, 'no more questions once the careers are there');

    // Something else holds the launcher: the backend doesn't take the change.
    const busy = await open(() => info({ blocked: true }), { replies: { 'set-show26-tokens': false } });
    busy.id('show26-career-0-set').click();
    await settle(busy, 1);
    busy.id('tokens-save').click();
    await settle(busy);
    assert.equal(busy.result(), approved.en.failed);
});

test('Tokens: only for a package that brings saves back itself', async () => {
    let reply = { ...info(), offered: false, asking: true };
    const view = await open(() => reply);
    assert.equal(view.id('show26-tokens-row').hidden, true);
    reply = info({ read: false, reading: true, careers: [] });
    await settle(view, 12);
    assert.equal(view.id('show26-tokens-row').hidden, true); // not a word before the careers are read
    reply = info();
    await settle(view, 12);
    assert.deepEqual(view.lines(), [approved.en.line]);
    const old = await open(() => info({ offered: false, changed: false }));
    assert.equal(old.id('show26-tokens-row').hidden, true);
    assert.equal(old.sent('get-show26-careers').filter(payload => payload?.refresh).length, 1);
});

test('Tokens: French and Russian have every text', async () => {
    for (const [language, line] of [['fr', 'Joe Random · 26 décembre, 20:02 · 871 tokens'], ['ru', 'Joe Random · 26 декабря, 20:02 · токены: 871']]) {
        const view = await open(() => info({ careers: [{ ...joe, undo: saved }] }), { language });
        assert.deepEqual(view.lines(), [line]);
        const i18n = view.window.LauncherI18n;
        for (const key of ['label', 'count', 'set', 'undo', 'none', 'ask', 'kept', 'save', 'cancel', 'number', 'undoAsk', 'goBack', 'saved', 'undone',
            'damaged', 'unknown', 'failed', 'another', 'interrupted', 'notice', 'noticeUndo', 'held']) {
            const text = i18n.t('show26Tokens.' + key);
            assert.notEqual(text, 'show26Tokens.' + key);
            i18n.setLanguage('en');
            const english = i18n.t('show26Tokens.' + key);
            i18n.setLanguage(language);
            if (key !== 'count') assert.notEqual(text, english, key);
        }
    }
});
