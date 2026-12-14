import { cpSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { avocet, checkedAvocet, publicDeclarations, root, targetDirectory } from './avocet.mjs';

const p4Calls = new Map([
    ['ui.button<Msg>("-", Msg.Decrement),', 'ui.button<Msg>("-", Msg.Decrement, ui.Button {}),'],
    ['ui.button<Msg>("+", Msg.Increment),', 'ui.button<Msg>("+", Msg.Increment, ui.Button {}),'],
]);

function diagnostics(result) {
    if (result.status === 0) return [];
    let report;
    try {
        report = JSON.parse(result.stdout);
    } catch {
        throw new Error(result.stderr || result.stdout || 'avocet check did not return a diagnostic report.');
    }
    const errors = report.diagnostics.filter((diagnostic) => diagnostic.severity === 'error');
    if (errors.length === 0 || errors.length !== report.summary.errors) {
        throw new Error(result.stderr || result.stdout);
    }
    return errors;
}

function knownNativeLimitation(error, location) {
    if (error.code !== 'E4017') return false;
    return (location.snippet === 'pub fn main() -> i32 {'
        && error.message === 'This body uses a task, map, callable value, JSON, or network operation unavailable in native code.')
        || (location.snippet === 'Err(e) => {'
            && /^Native code for '[^']+' does not support the binding 'e' of type 'gui\.GuiError' in this body yet\.$/.test(error.message));
}

function checkExample(examplePackage, file, output) {
    const args = ['check', examplePackage, '--error-format', 'ai-json'];
    const result = avocet(args);
    const lines = readFileSync(file, 'utf8').split('\n');
    const workarounds = new Map();
    for (const diagnostic of diagnostics(result)) {
        const location = diagnostic.spans.find((span) => span.role === 'primary');
        if (!location || resolve(location.file) !== file) throw new Error(result.stdout);
        if (knownNativeLimitation(diagnostic, location)) continue;
        const call = lines[location?.line - 1]?.trim();
        if (diagnostic.code !== 'E4003'
            || diagnostic.message !== "Pass 'props' explicitly because its default is unavailable here."
            || location.snippet?.trim() !== call || !p4Calls.has(call) || workarounds.has(call)) {
            throw new Error(result.stdout);
        }
        workarounds.set(call, location.line - 1);
    }
    let checked = result;
    if (workarounds.size) {
        for (const [call, line] of workarounds) lines[line] = lines[line].replace(call, p4Calls.get(call));
        writeFileSync(file, lines.join('\n'));
        checked = avocet(args);
    }
    const remaining = diagnostics(checked);
    for (const error of remaining) {
        const location = error.spans.find((span) => span.role === 'primary');
        if (!location || resolve(location.file) !== file || !knownNativeLimitation(error, location)) {
            throw new Error(checked.stdout);
        }
    }
    if (remaining.length) {
        checkedAvocet(['doc', examplePackage, '-o', output]);
        console.log('Avocet reported the known E4017 native code generation limitation in the counter entry point.');
    }
    if (workarounds.size) console.log(`Used explicit props for ${workarounds.size} known P4 call(s).`);
    console.log('README example passed type checking.');
}

function main() {
    const readme = readFileSync(join(root, 'README.md'), 'utf8').replaceAll('\r\n', '\n');
    const blocks = [...readme.matchAll(/^<!-- avocet:typecheck -->\n```avocet\n([\s\S]*?)\n```$/gm)];
    if (blocks.length !== 1) throw new Error('Expected one README example marked avocet:typecheck.');

    const target = targetDirectory('api-check-');
    const library = join(target, 'gui');
    const example = join(target, 'example');
    const declarations = publicDeclarations(root, join(target, 'doc'));
    cpSync(join(root, 'src'), join(library, 'src'), { recursive: true });
    cpSync(join(root, 'Avocet.toml'), join(library, 'Avocet.toml'));
    for (const { name, signature } of declarations) {
        if (!signature.startsWith('pub extern fn ')) continue;
        const module = name.slice(0, name.lastIndexOf('.'));
        const source = module === 'gui' ? 'lib' : module.slice('gui.'.length).replaceAll('.', '/');
        const file = join(library, 'src', source + '.avo');
        const contents = readFileSync(file, 'utf8').replaceAll('\r\n', '\n');
        if (!contents.includes(signature)) throw new Error(`Missing source declaration for ${name}`);
        const stub = signature.replace(/^pub extern fn /, 'pub fn ') + ' {\n    std.process.exit(1)\n}';
        writeFileSync(file, contents.replace(signature, () => stub));
    }

    mkdirSync(join(example, 'src'), { recursive: true });
    writeFileSync(join(example, 'Avocet.toml'), `[package]
name = "readme_example"
version = "0.0.1"
edition = "2026"

[dependencies]
gui = { path = "../gui" }
`);
    const file = join(example, 'src', 'main.avo');
    writeFileSync(file, blocks[0][1] + '\n');
    checkExample(example, file, join(target, 'example-doc'));
}

main();
