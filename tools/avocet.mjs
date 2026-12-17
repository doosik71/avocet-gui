import { spawnSync } from 'node:child_process';
import { cpSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

export const root = fileURLToPath(new URL('../', import.meta.url));

export function avocet(args, options = {}) {
    const result = spawnSync(process.env.AVOCET ?? 'avocet', args, {
        cwd: root,
        encoding: 'utf8',
        maxBuffer: 16 * 1024 * 1024,
        ...options,
    });
    if (result.error) throw result.error;
    return result;
}

export function checkedAvocet(args, options) {
    const { status, stdout, stderr } = avocet(args, options);
    if (status !== 0) {
        throw new Error([`avocet ${args.join(' ')} failed (${status})`, stdout, stderr].join('\n').trimEnd());
    }
    return stdout;
}

export function targetDirectory(prefix) {
    const target = join(root, 'target');
    mkdirSync(target, { recursive: true });
    return mkdtempSync(join(target, prefix));
}

export function publicDeclarations(packagePath, output) {
    checkedAvocet(['doc', packagePath, '-o', output]);
    // The doc generator also lists module-local public symbols from unexported modules.
    const manifest = readFileSync(join(packagePath, 'Avocet.toml'), 'utf8');
    const exports = manifest.match(/^exports\s*=\s*(\[[^\]]*\])/m);
    if (!exports) throw new Error('Missing exports in the GUI package manifest.');
    const modules = new Set(['gui', ...JSON.parse(exports[1]).map((module) => `gui.${module}`)]);
    const docs = readFileSync(join(output, 'llms.txt'), 'utf8').replaceAll('\r\n', '\n');
    const sections = docs.split(/^### `([^`\n]+)`\n/gm);
    if (sections.length === 1) {
        throw new Error('avocet doc did not produce any public declarations.');
    }
    const declarations = [];
    for (let section = 1; section < sections.length; section += 2) {
        const name = sections[section];
        if (!modules.has(name.slice(0, name.lastIndexOf('.')))) continue;
        const declaration = sections[section + 1].match(/^\n```avocet\n([\s\S]*?)\n```$(.*)/ms);
        if (!declaration) throw new Error(`Missing avocet doc signature for ${name}`);
        const members = [...declaration[2].split(/^Example:$/m, 1)[0].matchAll(/^- `(pub .*?)`$/gm)];
        declarations.push({ name, signature: declaration[1], members: members.map((match) => match[1]) });
    }
    return declarations;
}

export function copyGuiApi(directory) {
    const library = join(directory, 'gui');
    const declarations = publicDeclarations(root, join(directory, 'doc'));
    cpSync(join(root, 'src'), join(library, 'src'), { recursive: true });
    cpSync(join(root, 'Avocet.toml'), join(library, 'Avocet.toml'));
    const platform = process.platform === 'win32' ? 'windows' : 'linux';
    cpSync(join(root, 'native', 'include'), join(library, 'native', 'include'), { recursive: true });
    const nativeLib = join('native', 'build', platform, 'lib');
    cpSync(join(root, nativeLib), join(library, nativeLib), { recursive: true });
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
}

export function writeExamplePackage(directory, name, source, guiPath = '../gui') {
    mkdirSync(join(directory, 'src'), { recursive: true });
    writeFileSync(join(directory, 'Avocet.toml'), `[package]
name = "${name}"
version = "0.0.1"
edition = "2026"

[dependencies]
gui = { path = ${JSON.stringify(guiPath)} }
`);
    const file = join(directory, 'src', 'main.avo');
    writeFileSync(file, source);
    return file;
}
