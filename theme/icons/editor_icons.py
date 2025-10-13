from PIL import Image

import io

import cairosvg

strings = ""


import subprocess
import os

def convert(path):

    output = os.path.splitext(os.path.basename(path))[0]

    png_data = cairosvg.svg2png(url=path)

    image = Image.open(io.BytesIO(png_data))
    image = image.convert('RGBA')


    width = image
    height = image

    # Temporary PNG file
    temp_png = "temp_output.png"

    # Build Inkscape command
    cmd = ["inkscape"]

    # Add input file
    cmd.extend([path, "--export-type=png"])

    # Add dimensions if specified
    if width:
        cmd.append(f"--export-width={width}")
    if height:
        cmd.append(f"--export-height={height}")

    # Specify output file
    cmd.append(f"--export-filename={temp_png}")

    try:
        # Run Inkscape
        subprocess.run(cmd, check=True, capture_output=True)

        # Read PNG bytes
        with open(temp_png, 'rb') as f:
            png_bytes = f.read()

        # Generate header file
        array_name = os.path.splitext(os.path.basename(path))[0].replace('-', '_')

        with open(f"heme/icons/compiled/{output}.h", 'w') as f:
            f.write(f"// Auto-generated from {path}\n"
                    "#pragma once\n")

            # Write bytes in rows of 12
            for i in range(0, len(png_bytes), 12):
                chunk = png_bytes[i:i+12]
                hex_values = ', '.join(f'0x{b:02x}' for b in chunk)
                f.write(f"    {hex_values},\n")

            f.write("};\n\n")
            f.write(f"const unsigned int {array_name}_png_len = {len(png_bytes)};\n\n")
            f.write(f"#endif // {array_name.upper()}_H\n")

        print(f"Generated {output} ({len(png_bytes)} bytes)")


    finally:
        if os.path.exists(temp_png):
            os.remove(temp_png)


convert("theme/icons/Prime_005.svg")

# def svg_to_cpp_header(svg_path):
#     # Convert SVG to PNG
#     png_data = cairosvg.svg2png(url=svg_path)
#
#     image = Image.open(io.BytesIO(png_data))
#     image = image.convert('RGBA')
#
#     output_name = os.path.splitext(os.path.basename(svg_path))[0]
#
#     width = image.width
#     height = image.height
#
#     pixel_data = image.tobytes()
#
#     header = f"""// Generated from {svg_path}
#
# #pragma once
#
# static const unsigned int {output_name}_width = {width};
# static const unsigned int {output_name}_height = {height};
#
# static const unsigned char {output_name}_data[] = {{
# """
#
#     for i, byte in enumerate(pixel_data):
#         if i % 16 == 0:
#             header += "\n    "
#         header += f"0x{byte:02x}, "
#
#     header += "\n};\n"
#
#
#     with open(f'theme/icons/compiled/{output_name}.h', 'w') as f:
#         f.write(header)
#
#     global strings
#     strings += f'#include "{output_name}.h"\n"'
#
# svg_to_cpp_header('theme/icons/Prime_005.svg')
