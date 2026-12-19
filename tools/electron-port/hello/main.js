// The Electron port's first check (run-hello.sh): a window with a page, its
// title read back through the main process, IPC both ways, then quit. Each
// step prints an [ehello] line, which hello_check.py reads from the serial log.
const { app, BrowserWindow, ipcMain } = require('electron');
const path = require('path');

const log = (s) => console.log('[ehello] ' + s);
log(`main started: electron ${process.versions.electron}, chrome ${process.versions.chrome}, node ${process.versions.node}, ${process.platform}`);
process.on('uncaughtException', (e) => { log('error: ' + (e && e.stack || e)); });

ipcMain.handle('ping', (_e, n) => n + 1);
ipcMain.on('renderer-ready', (_e, info) => log('renderer ready: ' + info));

app.whenReady().then(async () => {
  log('ready');
  const win = new BrowserWindow({
    width: 800, height: 560, title: 'Electron on Zandex', backgroundColor: '#3060d0',
    webPreferences: { preload: path.join(__dirname, 'preload.js') },
  });
  win.webContents.on('did-finish-load', async () => {
    log('loaded: ' + win.webContents.getTitle());
    const sum = await win.webContents.executeJavaScript('1 + 2');
    log('executeJavaScript: ' + sum);
    if (process.env.EHELLO_QUIT !== '0') setTimeout(() => { log('quitting'); app.quit(); }, 8000);
  });
  win.webContents.on('render-process-gone', (_e, d) => log('renderer gone: ' + d.reason));
  await win.loadFile(path.join(__dirname, 'index.html'));
});
app.on('window-all-closed', () => { log('all windows closed'); app.quit(); });
app.on('will-quit', () => log('will quit'));
