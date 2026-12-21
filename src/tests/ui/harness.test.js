const assert = require('node:assert/strict');
const { page, test } = require('./harness');

test('a failed comparison of page elements names them without printing the page', async () => {
    const view = page({ scripts: ['core/i18n.js'] });
    const id = name => view.document.getElementById(name);
    const play = id('play');
    const mods = id('mods');
    assert.equal(play, id('play'));
    for (const compare of [assert.equal, assert.deepEqual]) {
        assert.throws(() => compare(play, null), { message: 'Expected null, got <button id=play>' });
        assert.throws(() => compare(play, mods), { message: 'Expected <button id=mods>, got <button id=play>' });
    }
});
