const { contextBridge, ipcRenderer } = require('electron');
contextBridge.exposeInMainWorld('zandex', {
  ping: (n) => ipcRenderer.invoke('ping', n),
  ready: (info) => ipcRenderer.send('renderer-ready', info),
});
