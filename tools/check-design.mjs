import { readdirSync, readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { avocet, copyGuiApi, root, targetDirectory, writeExamplePackage } from './avocet.mjs';

const [input, ...rest] = process.argv.slice(2);
if (rest.length) throw new Error('Usage: node tools/check-design.mjs [example-directory]');
const directory = input ? resolve(input) : join(root, 'examples', 'design');
const files = readdirSync(directory, { withFileTypes: true })
    .filter((entry) => entry.isFile() && entry.name.endsWith('.avo'))
    .map((entry) => entry.name)
    .sort();
if (!files.length) throw new Error(`No Avocet examples in ${directory}`);

const target = targetDirectory('api-design-');
copyGuiApi(target);
let passed = 0;
for (const [index, file] of files.entries()) {
    const name = `example_${index + 1}_${file.slice(0, -4).replace(/[^a-zA-Z0-9_]/g, '_')}`;
    const example = join(target, name);
    writeExamplePackage(example, name, readFileSync(join(directory, file), 'utf8'));
    // The documentation pipeline checks the package's types before native code generation.
    const result = avocet(['doc', example, '-o', join(example, 'doc')]);
    if (result.status === 0) {
        passed++;
        console.log(`${file}: PASS`);
    } else {
        console.error(`${file}: FAIL\n${result.stdout}${result.stderr}`);
    }
}
console.log(`Design examples: ${passed}/${files.length} passed`);
process.exitCode = passed === files.length ? 0 : 1;
