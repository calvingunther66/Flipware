import io
import logging
import subprocess

ICONS_SUPPORTED_FORMATS = ["png"]

BITREV_LUT = bytes(int(f"{b:08b}"[::-1], 2) for b in range(256))


def image_to_xbm_bytes(im) -> bytes:
    from PIL import ImageOps

    bw = ImageOps.invert(im.convert("1"))
    return bw.tobytes().translate(BITREV_LUT)


def _parse_xbm(output: bytes) -> tuple[int, int, bytes]:
    f = io.StringIO(output.decode().strip())
    width = int(f.readline().strip().split(" ")[2])
    height = int(f.readline().strip().split(" ")[2])
    data = f.read().strip().replace("\n", "").replace(" ", "").split("=")[1][:-1]
    data_str = data[1:-1].replace(",", " ").replace("0x", "")
    return width, height, bytes(bytearray.fromhex(data_str))


class Image:
    def __init__(self, width: int, height: int, data: bytes):
        self.width = width
        self.height = height
        self.data = data

    def write(self, filename):
        with open(filename, "wb") as file:
            file.write(self.data)

    def data_as_carray(self):
        return (
            "{" + "".join("0x{:02x},".format(img_byte) for img_byte in self.data) + "}"
        )


def is_file_an_icon(filename):
    extension = filename.lower().split(".")[-1]
    return extension in ICONS_SUPPORTED_FORMATS


class ImageTools:
    __pil_unavailable = False
    __hs2_unavailable = False

    def __init__(self):
        self.logger = logging.getLogger()

    def png2raw(self, file) -> tuple[int, int, bytes]:
        if not self.__pil_unavailable:
            try:
                from PIL import Image as PILImage
            except ImportError:
                self.__pil_unavailable = True
                self.logger.info("pillow module is missing, using convert cli util")
            else:
                with PILImage.open(file) as im:
                    return im.width, im.height, image_to_xbm_bytes(im)

        output = subprocess.check_output(["convert", file, "xbm:-"])
        assert output
        return _parse_xbm(output)

    def xbm2hs(self, data):
        if self.__hs2_unavailable:
            return subprocess.check_output(
                ["heatshrink", "-e", "-w8", "-l4"], input=data
            )

        try:
            import heatshrink2
        except ImportError:
            self.__hs2_unavailable = True
            self.logger.info("heatshrink2 module is missing, using heatshrink cli util")
            return self.xbm2hs(data)

        return heatshrink2.compress(data, window_sz2=8, lookahead_sz2=4)


__tools = ImageTools()


def file2image(file):
    width, height, data_bin = __tools.png2raw(file)

    # Encode icon data with LZSS
    data_encoded_str = __tools.xbm2hs(data_bin)

    assert data_encoded_str

    data_enc = bytearray(data_encoded_str)
    data_enc = bytearray([len(data_enc) & 0xFF, len(data_enc) >> 8]) + data_enc

    # Use encoded data only if its length less than original, including header
    if len(data_enc) + 2 < len(data_bin) + 1:
        data = b"\x01\x00" + data_enc
    else:
        data = b"\x00" + data_bin

    return Image(width, height, data)
