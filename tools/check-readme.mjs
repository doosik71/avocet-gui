import { readFileSync } from 'node:fs';
import { join, relative, sep } from 'node:path';
import { checkedAvocet, root, targetDirectory, writeExamplePackage } from './avocet.mjs';

const readme = readFileSync(join(root, 'README.md'), 'utf8').replaceAll('\r\n', '\n');
const blocks = [...readme.matchAll(/^<!-- avocet:typecheck -->\n```avocet\n([\s\S]*?)\n```$/gm)];
if (blocks.length !== 1) throw new Error('Expected one README example marked avocet:typecheck.');

const target = targetDirectory('readme-check-');
const example = join(target, 'example');
const guiPath = relative(example, root).split(sep).join('/');
writeExamplePackage(example, 'readme_example', blocks[0][1] + '\n', guiPath);

const executable = join(target, process.platform === 'win32' ? 'readme-example.exe' : 'readme-example');
checkedAvocet(['build', example, '-o', executable]);
console.log(`README example built successfully (${relative(root, executable)}).`);
