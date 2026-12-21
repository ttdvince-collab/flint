import sys

source, name, output = sys.argv[1:4]
data = open(source, "rb").read() + b"\0"
rows = [", ".join(str(b) for b in data[i:i + 24]) for i in range(0, len(data), 24)]
with open(output, "w") as out:
    out.write(f"const unsigned char {name}[] = {{\n" + ",\n".join(rows) + "\n};\n")
    out.write(f"const unsigned long {name}_length = {len(data) - 1};\n")
