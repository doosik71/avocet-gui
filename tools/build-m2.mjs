import { spawnSync } from 'node:child_process';
import { mkdirSync } from 'node:fs';
import { join } from 'node:path';
import { root } from './avocet.mjs';

const platform = { win32: 'windows', linux: 'linux' }[process.platform];
const mode = process.argv[2];
if (!platform || process.argv.length > 3 || (mode && !['--run', '--smoke'].includes(mode))) {
    console.error('Usage on Windows or Linux: node tools/build-m2.mjs [--run|--smoke]');
    process.exit(2);
}

function run(program, args) {
    const result = spawnSync(program, args, { cwd: root, stdio: 'inherit' });
    if (result.error) throw result.error;
    if (result.status !== 0) process.exit(result.status ?? 1);
}

const build = join('native', 'build', platform);
const output = join('target', 'm2', platform);
const binary = join(output, platform === 'windows' ? 'window-events.exe' : 'window-events');
mkdirSync(join(root, output), { recursive: true });
run('cmake', ['-S', 'native', '-B', build, '-DCMAKE_BUILD_TYPE=Release']);
run('cmake', ['--build', build, '--config', 'Release']);
run(process.env.AVOCET ?? 'avocet', ['build', 'examples/window-events', '-o', binary]);
if (mode) run(join(root, binary), mode === '--smoke' ? ['--smoke'] : []);
