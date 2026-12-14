import assert from 'node:assert/strict';
import test from 'node:test';
import { missingSignatures } from './api-snapshot.mjs';

const text = 'gui.ui.text\tpub fn text<M>(content: str, props: Text = Text {}) -> Node<M>';
const variant = 'gui.layout.Align\tvariant Center';
const baseline = [variant, text];

test('API comparison allows additions and ignores entry order', () => {
    const added = 'gui.layout.Align\tvariant Stretch';
    assert.deepEqual(missingSignatures(baseline, [text, added, variant]), []);
});

test('API comparison reports a removed enum member', () => {
    assert.deepEqual(missingSignatures(baseline, [text]), [variant]);
});

test('API comparison reports a changed function default', () => {
    const changed = text.replace(' = Text {}', '');
    assert.deepEqual(missingSignatures(baseline, [variant, changed]), [text]);
});
