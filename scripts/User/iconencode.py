import heatshrink2
import argparse
import io

parser = argparse.ArgumentParser(description="Turn icon char arrays back into .xbm")

parser.add_argument("infile", metavar="i", help="Input file")
parser.add_argument(
    "Width",
    metavar="W",
    type=int,
    nargs="?",
    default="128",
    help="Width of the image. Find from meta.txt or directory name",
)
parser.add_argument(
    "Height",
    metavar="H",
    type=int,
    nargs="?",
    default="64",
    help="Height of the image. Find from meta.txt or directory name",
)
args = vars(parser.parse_args())

filename = args["infile"].split(".")[0]

imageWidth = args["Width"]
imageHeight = args["Height"]
dims = str(imageWidth) + "x" + str(imageHeight)

with open(args["infile"], "rb") as f:
    output = f.read()
f = io.StringIO(output.decode().strip())

data = f.read().strip().replace(";", "").replace("{", "").replace("}", "")
data_str = data.replace(",", "").replace("0x", "")
data_bin = bytearray.fromhex(data_str)

data_encoded_str = heatshrink2.compress(data_bin, window_sz2=8, lookahead_sz2=4)

b = list(data_encoded_str)

c = ",".join(f"0x{my_int:02x}" for my_int in b)

# a bit ugly.

framename = "_I_" + filename + "_" + dims
print(len(b))
# d=len(b)
# if b > 255 split 0x1234 into 0x34,0x12
# d=hex(len(b))

char_out = "const uint8_t " + framename + "_0[] = {" + str(c) + ",};"
char_out2 = "const uint8_t " + framename + "[] = {" + framename + "_0};"
# data=bytes_out
print(char_out)
print(char_out2)
# w.write(data)
# w.close()
