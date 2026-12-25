import { build } from 'vite';
import { cp, mkdir, readFile, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('.', import.meta.url));
const output = await build({
  root,
  build: {
    write: false,
    minify: false,
    target: 'es2022',
    lib: { entry: fileURLToPath(new URL('src/main.ts', import.meta.url)), name: 'ReaWebStarter', formats: ['iife'] }
  }
});

// Vite serves the TypeScript entry in development. Ship its compiled code inside the page.
const bundle = Array.isArray(output) ? output[0] : output;
const entry = bundle.output.find(file => file.type === 'chunk' && file.isEntry);
const html = await readFile(new URL('index.html', import.meta.url), 'utf8');
const tag = '<script type="module" src="/src/main.ts"></script>';
if (!entry || !html.includes(tag)) throw new Error('Missing modern starter entry');
const script = entry.code.replace(/<\/script/gi, '<\\/script');
const page = html.replace(tag, () => '<script id="demo-js">\n' + script + '\n  </script>');

// Preserve the Runtime's dist/.reawebapi/identity.json across builds.
const dist = new URL('dist/', import.meta.url);
await mkdir(dist, { recursive: true });
await cp(new URL('public/', import.meta.url), dist, { recursive: true });
await writeFile(new URL('index.html', dist), page);
