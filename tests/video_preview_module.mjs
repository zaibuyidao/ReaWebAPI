import { readFile } from 'node:fs/promises';

const html = await readFile(new URL('../examples/integrations/video-preview/index.html', import.meta.url), 'utf8');
// Load the shared renderer and worker code without starting the REAPER-facing UI.
const sections = html.match(/<script type="module" id="video-preview-js">([\s\S]*?)^\/\/ BEGIN app\r?\n([\s\S]*?)^\/\/ END app$/m);
if (!sections) throw new Error('Video Preview JavaScript sections are missing');

const [, rendererSource, appSource] = sections;
export { appSource };
export const videoPreview = await import(`data:text/javascript;base64,${Buffer.from(rendererSource).toString('base64')}`);
