import json

import subprocess

from pathlib import Path

# read JSON data into a dictionary
with open('settings.json', 'r') as file:
    json_data = json.load(file)

""" Use the JSON data to create the proper file executable name"""
def create_string(read_data) -> str:
    string = f"{read_data['name']}_v{read_data['version']}_{read_data['v_type']}_.x86_64"
    return string

# use the data to create a string
file_string = (create_string(json_data))


current_dir = Path(__file__).parent

executable_dir = current_dir / 'cmake-build-debug'

subprocess.run([f'./{file_string}'], cwd=executable_dir)
