const assert = require('node:assert/strict');
const { page, test } = require('./harness');

function open(replies) {
    const requests = [];
    const view = page({
        scripts: ['core/i18n.js', 'core/focus-nav.js', 'app/launcher-update.js', 'app/game-channel-view.js', 'app/main.js'],
        backend: { handle(command, payload) {
            requests.push({ command, payload });
            if (command in replies) return typeof replies[command] === 'function' ? replies[command](payload) : replies[command];
            return ({
                'get-games': [{ key: 'show26', displayName: 'MLB The Show 26', state: 'notSetUp',
                    features: { preview: true, runtimeChannel: true }, commands: { status: 'get-show26', playStatus: 'get-show26-play' } }],
                'get-settings': { language: 'en', playerName: 'Player' },
                'get-show26': { ready: true, setUp: true },
                'get-show26-play': { phase: 'idle' },
                'get-launcher-update': { enabled: false }
            })[command] ?? null;
        } }
    });
    return { ...view, id: name => view.document.getElementById(name), requests };
}

test('Show 26 hides the spread lighting switch when the package does not offer it', async () => {
    const view = open({
        'get-show26-render-size': { value: 'full', sizes: ['full'],
            spreadLighting: { offered: false, value: 'on' } }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-spread-lighting-row').hidden, true);
    assert.equal(view.requests.some(({ command }) => command === 'set-show26-spread-lighting'), false);
});

test('Show 26 settings keep following the package after one failed request', async () => {
    let calls = 0;
    const view = open({
        'get-show26-render-size': () => {
            calls += 1;
            if (calls === 2) throw new Error('one request failed');
            return { value: 'full', sizes: ['full'], spreadLighting: { offered: calls > 2 } };
        }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-spread-lighting-row').hidden, true);
    await view.clock.advance(400);
    assert.equal(calls, 2);
    await view.clock.advance(400);
    assert.equal(calls, 3);
    assert.equal(view.id('show26-spread-lighting-row').hidden, false);
});

test('Show 26 spread lighting starts off and switches with the keyboard and mouse', async () => {
    let saved = { offered: true };
    const view = open({
        'get-show26-render-size': () => ({ value: 'full', sizes: ['full'], spreadLighting: saved }),
        'set-show26-spread-lighting': ({ value }) => {
            saved = { ...saved, value };
            return { accepted: true, spreadLighting: saved };
        }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    assert.equal(view.id('show26-spread-lighting-row').hidden, false);
    const group = view.id('show26-spread-lighting');
    const on = view.id('show26-spread-lighting-choice-on');
    const off = view.id('show26-spread-lighting-choice-off');
    assert.equal(group.getAttribute('role'), 'radiogroup');
    assert.equal(group.getAttribute('aria-labelledby'), 'show26-spread-lighting-label');
    assert.equal(group.getAttribute('aria-describedby'), 'show26-spread-lighting-help show26-spread-lighting-result');
    const checked = button => [button.getAttribute('aria-checked'), button.getAttribute('tabindex')];
    assert.deepEqual(checked(off), ['true', '0']);
    assert.deepEqual(checked(on), ['false', '-1']);
    off.focus();
    view.window.FocusNav.press('ArrowLeft', 'key');
    await view.clock.advance(0);
    assert.equal(view.document.activeElement, on);
    assert.deepEqual(checked(on), ['true', '0']);
    assert.deepEqual(checked(off), ['false', '-1']);

    off.click();
    await view.clock.advance(0);
    off.click();
    await view.clock.advance(0);
    assert.deepEqual(checked(off), ['true', '0']);
    assert.deepEqual(view.requests.filter(({ command }) => command === 'set-show26-spread-lighting')
        .map(({ payload }) => payload.value), ['on', 'off']);
});

test('Show 26 spread lighting restores the saved choice and announces a failed save', async () => {
    const spreadLighting = { offered: true, value: 'off' };
    const view = open({
        'get-show26-render-size': { value: 'full', sizes: ['full'], spreadLighting },
        'set-show26-spread-lighting': { accepted: false, spreadLighting }
    });
    await view.clock.advance(0);
    view.id('game-settings-open').click();
    await view.clock.advance(0);
    view.id('show26-spread-lighting-choice-on').click();
    await view.clock.advance(0);
    const result = view.id('show26-spread-lighting-result');
    assert.equal(view.id('show26-spread-lighting-choice-off').getAttribute('aria-checked'), 'true');
    assert.equal(result.hidden, false);
    assert.equal(result.getAttribute('role'), 'status');
    assert.equal(result.textContent, 'Could not save this setting.');
});

test('Show 26 spread lighting reads in all four languages', async () => {
    const buttons = { en: ['On', 'Off'], fr: ['Activé', 'Désactivé'], es: ['Sí', 'No'], ru: ['Вкл.', 'Выкл.'] };
    for (const [language, label, help] of [
        ['en', 'Shorter pause before pitches (experimental)',
            'The stadium lighting can change up to a few minutes of game time late. Applies the next time you Play.'],
        ['fr', 'Pause plus courte avant les lancers (expérimental)',
            'L’éclairage du stade peut changer avec quelques minutes de retard dans le jeu. Ce réglage s’applique la prochaine fois que vous appuyez sur Jouer.'],
        ['es', 'Pausa más corta antes de los lanzamientos (experimental)',
            'La iluminación del estadio puede cambiar con unos minutos de retraso en el tiempo del partido. Se aplica la próxima vez que pulses Jugar.'],
        ['ru', 'Пауза перед подачами короче (экспериментально)',
            'Освещение стадиона может меняться с задержкой в несколько минут игрового времени. Настройка вступит в силу при следующем нажатии кнопки «Играть».']
    ]) {
        const view = open({
            'get-settings': { language },
            'get-show26-render-size': { value: 'full', sizes: ['full'], spreadLighting: { offered: true, value: 'off' } }
        });
        await view.clock.advance(0);
        view.id('game-settings-open').click();
        await view.clock.advance(0);
        assert.equal(view.id('show26-spread-lighting-label').textContent, label);
        assert.equal(view.id('show26-spread-lighting-help').textContent, help);
        assert.equal(view.id('show26-spread-lighting-choice-on').textContent, buttons[language][0]);
        assert.equal(view.id('show26-spread-lighting-choice-off').textContent, buttons[language][1]);
    }
});
