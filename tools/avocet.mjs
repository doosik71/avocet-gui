import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync } from 'node:fs';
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
    const docs = readFileSync(join(output, 'llms.txt'), 'utf8').replaceAll('\r\n', '\n');
    const sections = docs.split(/^### `([^`\n]+)`\n/gm);
    if (sections.length === 1) {
        throw new Error('avocet doc did not produce any public declarations.');
    }
    const declarations = [];
    for (let section = 1; section < sections.length; section += 2) {
        const name = sections[section];
        const declaration = sections[section + 1].match(/^\n```avocet\n([\s\S]*?)\n```$(.*)/ms);
        if (!declaration) throw new Error(`Missing avocet doc signature for ${name}`);
        const members = [...declaration[2].split(/^Example:$/m, 1)[0].matchAll(/^- `(pub .*?)`$/gm)];
        declarations.push({ name, signature: declaration[1], members: members.map((match) => match[1]) });
    }
    return declarations;
}
