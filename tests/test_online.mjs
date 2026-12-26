import test from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { join } from 'node:path';
import { createHash } from 'node:crypto';
import { boards, compareVersion, latestRelease, getUpdate } from '../tools/web-installer/release.mjs';
import { detectBoard, prepareInstall, writeInstall } from '../tools/web-installer/flash.mjs';
import { Client } from '../tools/web-configurator/protocol.mjs';

function mockLoader(board) {
  return {
    chip: { CHIP_NAME: board.chip, IMAGE_CHIP_ID: board.chipId },
    async detectChip() {},
    async getSecurityInfo() {
      return { chipId: board.chipId, flashCryptCnt: 0,
        parsedFlags: { SECURE_BOOT_EN: false, SECURE_DOWNLOAD_ENABLE: false } };
    },
    async runStub() { this.IS_STUB = true; },
    async detectFlashSize() { return board.size; },
    writes: [],
    async writeFlash({ eraseAll, flashSize, fileArray }) {
      assert.equal(eraseAll, false);
      assert.equal(flashSize, 'keep');
      this.writes.push(...fileArray);
    },
    async flashMd5sum(address, length) {
      const last = this.writes.at(-1);
      assert.equal(address, last.address);
      assert.equal(length, last.data.length);
      return createHash('md5').update(last.data).digest('hex');
    },
  };
}

test('only offer an upgrade to a newer stable release', () => {
  assert.equal(compareVersion('1.9.0', '1.10.0'), -1);
  assert.equal(compareVersion('2.0.0', '1.9.0'), 1);
  assert.equal(compareVersion('1.3.0', '1.3.0'), 0);
  for (const v of ['1.1.0-dev', 'v1.0', '1.3.0-rc.1', '1.3.0+local', '../1.3.0'])
    assert.equal(compareVersion(v, '1.3.0'), null);
});

test('unsupported chips, protected chips and wrong flash sizes cannot reach a write', async () => {
  for (const change of [{ chip: { CHIP_NAME: 'ESP32-S3', IMAGE_CHIP_ID: 9 } },
    { detectFlashSize: async () => '8MB' }, { secureDownloadMode: true },
    { getSecurityInfo: async () => ({ flashCryptCnt: 1, chipId: 5 }) },
    { getSecurityInfo: async () => ({ flashCryptCnt: 0, chipId: 5, parsedFlags: { SECURE_BOOT_EN: true } }) }]) {
    const loader = Object.assign(mockLoader(boards[0]), change);
    await assert.rejects(detectBoard(loader));
    assert.deepEqual(loader.writes, []);
  }
});

test('reject changed device state before the automatic update begins', async () => {
  const client = new Client(null);
  const info = { board: boards[0].id, capacity: 100, protocol: 1, layout: 1, version: '1.2.0', elf_sha256: 'old' };
  const pkg = { metadata: { ...info, version: '1.3.0' }, image: new Uint8Array(32) };
  for (const changes of [{ capacity: 200 }, { version: '1.4.0' }, { camera_busy: true }, { reset_pending: 1 }, { elf_sha256: 'new' }]) {
    client.info = async () => ({ ...info, ...changes });
    await assert.rejects(client.update(pkg, undefined, undefined, info), /status changed/);
  }
});

const site = process.env.ROTORREC_PAGES;
for (const board of boards) {
  test(board.key + ' release files, USB layout, readback and corruption handling', { skip: !site }, async t => {
    let corrupt = false;
    t.mock.method(globalThis, 'fetch', async url => {
      const path = url.pathname.split('/firmware/')[1];
      assert(path && !path.includes('..'));
      const data = await readFile(join(site, 'firmware', path));
      if (corrupt) data[64] ^= 1;
      return new Response(data);
    });
    const loader = mockLoader(board);
    assert.equal(await detectBoard(loader), board);
    const release = await latestRelease();
    const pkg = await getUpdate(release, board);
    assert.equal(pkg.metadata.product, 'RotorREC'); // Stable protocol v1 identity.
    assert.equal(pkg.metadata.board, board.id);
    assert.equal(pkg.metadata.elf_sha256, release.boards[board.id].elf_sha256);
    const files = await prepareInstall(board, release);
    assert.deepEqual(loader.writes, []);
    const progress = [];
    await writeInstall(loader, board, files, n => progress.push(n));
    assert.deepEqual(loader.writes.map(f => f.address), [0, 0x8000, 0xf000, 0x20000]);
    assert.equal(progress.at(-1), 100);
    assert.deepEqual(loader.writes.at(-1).data, pkg.image);
    loader.writes = [];
    loader.flashMd5sum = async () => 'bad';
    await assert.rejects(writeInstall(loader, board, files, () => {}), /verification failed/);
    assert.equal(loader.writes.length, 1);
    await assert.rejects(writeInstall(loader, board, files.reverse(), () => {}), /layout/);
    corrupt = true;
    await assert.rejects(getUpdate(release, board), /verification failed/);
    await assert.rejects(prepareInstall(board, release), /verification failed/);
  });
}
