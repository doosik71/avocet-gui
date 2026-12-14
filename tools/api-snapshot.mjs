import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { checkedAvocet, publicDeclarations, root, targetDirectory } from './avocet.mjs';

function compilerIndex() {
    const request = {
        jsonrpc: '2.0',
        id: 1,
        method: 'resources/read',
        params: { uri: 'avocet://project/api-index' },
    };
    const output = checkedAvocet(['mcp', '--workspace', join(root, 'src')], {
        input: JSON.stringify(request) + '\n',
    });
    const response = JSON.parse(output);
    if (response.error) throw new Error(response.error.message);
    const { modules } = JSON.parse(response.result.contents[0].text);
    return new Map(modules.flatMap(({ module, symbols }) => symbols.map((symbol) => [
        module === 'lib' ? `gui.${symbol.name}` : `gui.${module}.${symbol.name}`,
        symbol,
    ])));
}

// The doc generator omits parameter defaults on implemented functions. Read the declaration
// from the compiler's source location so implementing an extern preserves the same snapshot.
function functionSignature(source, symbol) {
    const lines = source.split(/\r?\n/);
    const item = lines.slice(symbol.line - 1, symbol.end_line).join('\n').trimStart();
    if (!item.startsWith('pub fn ')) throw new Error(`Expected source for ${symbol.qualified_name}`);

    let depth = 0;
    const tokens = /"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\/\/[^\n]*|\/\*[\s\S]*?\*\/|[()[\]{}]/g;
    for (const { 0: token, index } of item.matchAll(tokens)) {
        if (token === '{' && depth === 0) return item.slice(0, index).trimEnd();
        if (token === '(' || token === '[' || token === '{') depth++;
        if (token === ')' || token === ']' || token === '}') depth--;
    }
    throw new Error(`Missing function body for ${symbol.qualified_name}`);
}

function snapshotEntries() {
    const declarations = publicDeclarations(root, targetDirectory('api-doc-'));
    const index = compilerIndex();
    const entries = [];
    for (const { name, signature, members } of declarations) {
        let apiSignature = signature.replace(/^pub extern fn /, 'pub fn ');
        if (signature.startsWith('pub fn ') || signature.startsWith('pub enum ')) {
            const symbol = index.get(name);
            if (!symbol) throw new Error(`Missing compiler index entry for ${name}`);
            if (signature.startsWith('pub fn ')) {
                apiSignature = functionSignature(readFileSync(join(root, 'src', symbol.file), 'utf8'), symbol);
            } else {
                // llms.txt leaves enum variants out of its public member list.
                for (const member of symbol.members ?? []) {
                    if (member.kind === 'variant') entries.push(`${name}\tvariant ${member.signature}`);
                }
            }
        }
        entries.push(`${name}\t${apiSignature.replace(/\r?\n/g, '\\n')}`);
        for (const member of members) entries.push(`${name}\t${member}`);
    }
    return entries.sort();
}

export function missingSignatures(baseline, current) {
    const counts = new Map();
    for (const entry of current) counts.set(entry, (counts.get(entry) ?? 0) + 1);
    return baseline.filter((entry) => {
        const count = counts.get(entry) ?? 0;
        if (count === 0) return true;
        counts.set(entry, count - 1);
        return false;
    });
}

function main() {
    const [mode, ...rest] = process.argv.slice(2);
    if (rest.length || !['--check', '--write'].includes(mode)) {
        throw new Error('Usage: node tools/api-snapshot.mjs --check|--write');
    }
    const file = join(root, 'api', 'gui.api');
    const current = snapshotEntries();
    if (mode === '--write') {
        writeFileSync(file, current.join('\n') + '\n');
        console.log(`Wrote api/gui.api (${current.length} entries)`);
        return;
    }
    const baseline = readFileSync(file, 'utf8').trimEnd().split(/\r?\n/);
    const missing = missingSignatures(baseline, current);
    if (missing.length) {
        console.error('Public API signatures changed or removed:\n' + missing.map((line) => `- ${line}`).join('\n'));
        process.exitCode = 1;
    } else {
        console.log(`API snapshot check passed (${baseline.length} baseline entries)`);
    }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) main();
