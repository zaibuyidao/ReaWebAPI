const fs = require('node:fs');
const path = require('node:path');

function demoScript(folder) {
  const page = path.join(__dirname, '..', 'examples', folder, 'index.html');
  const html = fs.readFileSync(page, 'utf8');
  const match = html.match(/<script\b[^>]*\bid="demo-js"[^>]*>([\s\S]*?)<\/script>/);
  if (!match) throw new Error('Missing inline demo script in ' + page);
  return match[1];
}

module.exports = { demoScript };
