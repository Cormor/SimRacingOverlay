'use strict';
const fs = require('node:fs');
const path = require('node:path');
const { app, BrowserWindow } = require('electron');

const sizes = [16, 20, 24, 32, 48, 64, 128, 256];
const assets = path.join(__dirname, '../assets');
const svg = fs.readFileSync(path.join(assets, 'app-icon.svg'));
const source = 'data:image/svg+xml;base64,' + svg.toString('base64');

async function renderIcons() {
  const win = new BrowserWindow({ show: false, webPreferences: { offscreen: true, sandbox: true } });
  try {
    await win.loadURL('about:blank');
    const images = await win.webContents.executeJavaScript(`(async () => {
      const image = new Image();
      image.src = ${JSON.stringify(source)};
      await image.decode();
      const canvas = document.createElement('canvas');
      return ${JSON.stringify(sizes)}.map(size => {
        canvas.width = canvas.height = size;
        canvas.getContext('2d').drawImage(image, 0, 0, size, size);
        return canvas.toDataURL('image/png').split(',')[1];
      });
    })()`);
    return images.map(image => Buffer.from(image, 'base64'));
  } finally {
    win.destroy();
  }
}

app.whenReady().then(async () => {
  const images = await renderIcons();
  const header = Buffer.alloc(6 + 16 * sizes.length);
  header.writeUInt16LE(1, 2);
  header.writeUInt16LE(sizes.length, 4);

  let offset = header.length;
  images.forEach((data, index) => {
    const entry = 6 + 16 * index;
    header[entry] = header[entry + 1] = sizes[index] % 256;
    header.writeUInt16LE(1, entry + 4);
    header.writeUInt16LE(32, entry + 6);
    header.writeUInt32LE(data.length, entry + 8);
    header.writeUInt32LE(offset, entry + 12);
    offset += data.length;
  });
  fs.writeFileSync(path.join(assets, 'app.ico'), Buffer.concat([header, ...images]));
  app.exit(0);
}).catch(error => {
  console.error(error);
  app.exit(1);
});
