import { boards, getUpdate, verifiedFile } from './release.mjs';

export async function detectBoard(loader) {
  await loader.detectChip('default_reset', 4);
  const board = boards.find(b => b.chip === loader.chip.CHIP_NAME && b.chipId === loader.chip.IMAGE_CHIP_ID);
  if (!board) throw new Error('This installer only supports the C3-Zero and C6-LCD-1.47.');
  const security = await loader.getSecurityInfo();
  if (loader.secureDownloadMode || security.chipId !== board.chipId || security.flashCryptCnt !== 0 ||
      security.parsedFlags?.SECURE_BOOT_EN !== false || security.parsedFlags?.SECURE_DOWNLOAD_ENABLE !== false)
    throw new Error('Protected or unidentified device. Installation is unavailable.');
  await loader.chip.postConnect?.(loader);
  await loader.runStub();
  if (!loader.IS_STUB || await loader.detectFlashSize() !== board.size)
    throw new Error('Flash capacity does not match ' + board.name + '. Installation stopped.');
  return board;
}

// Layout 1. Never merge the gaps: NVS occupies 0x9000–0xefff.
const layout = [
  ['bootloader.bin', 0, 0x8000],
  ['partitions.bin', 0x8000, 0x1000],
  ['otadata.bin', 0xf000, 0x2000],
  ['app.bin', 0x20000],
];

export async function prepareInstall(board, release) {
  const files = [];
  for (const [name, address, limit = board.capacity] of layout) {
    const data = name === 'app.bin' ? (await getUpdate(release, board)).image :
      await verifiedFile(release, board, name, limit);
    const entry = release.boards[board.id][name];
    if (data.length !== entry?.size || data.length > limit || data.length % 4 ||
        !/^[a-f0-9]{32}$/.test(entry.md5)) throw new Error('Invalid installation file.');
    if (name === 'bootloader.bin' && (data[0] !== 0xe9 || data[12] !== board.chipId || data[13] !== 0))
      throw new Error('Bootloader chip mismatch.');
    files.push({ name, address, data, md5: entry.md5 });
  }
  return files;
}

export async function writeInstall(loader, board, files, progress) {
  if (loader.chip.CHIP_NAME !== board.chip || await loader.detectFlashSize() !== board.size ||
      files.length !== layout.length || files.some((f, i) => f.address !== layout[i][1] ||
        f.name !== layout[i][0] || !f.data.length || f.data.length > (layout[i][2] || board.capacity)))
    throw new Error('Board or flash layout mismatch. Detect the board again.');
  const total = files.reduce((sum, file) => sum + file.data.length, 0);
  let done = 0;
  for (const file of files) {
    // The release already specifies DIO, flash size and speed in its bootloader.
    // Preserve those bytes and use esptool's device-side checksum after each write.
    await loader.writeFlash({
      fileArray: [{ address: file.address, data: file.data }],
      flashSize: 'keep', flashMode: 'keep', flashFreq: 'keep',
      eraseAll: false, compress: true,
      reportProgress: (_, written, length) => progress(Math.floor(99 * (done + file.data.length * written / length) / total)),
    });
    if (await loader.flashMd5sum(file.address, file.data.length) !== file.md5)
      throw new Error('Flash verification failed for ' + file.name + '.');
    done += file.data.length;
  }
  progress(100);
}
