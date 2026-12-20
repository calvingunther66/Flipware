// Test update packages: a small tar.gz with the layout of a real one.
import zlib from "node:zlib";

// ---- a tar writer for test packages ----
function tarHeader(name, size, type) {
  const h = Buffer.alloc(512);
  h.write(name, 0, 100, "utf8");
  h.write("0000644\0", 100);
  h.write("0000000\0", 108);
  h.write("0000000\0", 116);
  h.write(size.toString(8).padStart(11, "0") + "\0", 124);
  h.write("00000000000\0", 136);
  h.write("        ", 148);
  h.write(type, 156);
  h.write("ustar\0" + "00", 257);
  let sum = 0;
  for (const b of h) sum += b;
  h.write(sum.toString(8).padStart(6, "0") + "\0 ", 148);
  return h;
}
export function makeTar(entries) {
  const parts = [];
  for (const [name, data] of entries) {
    if (data === null) parts.push(tarHeader(name, 0, "5"));
    else {
      parts.push(
        tarHeader(name, data.length, "0"),
        data,
        Buffer.alloc((512 - (data.length % 512)) % 512),
      );
    }
  }
  parts.push(Buffer.alloc(1024));
  return Buffer.concat(parts);
}
export function samplePackage() {
  const rnd = (n, seed) => {
    const b = Buffer.alloc(n);
    let x = seed;
    for (let i = 0; i < n; i++) {
      x = (x * 1103515245 + 12345) >>> 0;
      b[i] = x >>> 24;
    }
    return b;
  };
  return zlib.gzipSync(
    makeTar([
      ["f7-update-test/", null],
      ["f7-update-test/firmware.dfu", rnd(70000, 1)],
      ["f7-update-test/radio.bin", rnd(4096, 2)], // a multiple of 512
      ["f7-update-test/resources.tar.gz", rnd(150001, 3)],
      ["f7-update-test/splash.bin", rnd(279, 4)],
      [
        "f7-update-test/update.fuf",
        Buffer.from(
          "Filetype: Flipper firmware upgrade configuration\nVersion: 2\nInfo: test\nTarget: 7\nLoader: updater.bin\n",
        ),
      ],
      ["f7-update-test/updater.bin", rnd(12000, 5)],
    ]),
  );
}
