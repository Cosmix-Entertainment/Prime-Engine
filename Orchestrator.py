import os.path

# import theme.icons.editor_icons

# def main():
#     print("-- [Orchestrator] Started")
#
#     print("-- [Orchestrator] Generating Test File")
#     f = open("test.h", "x")
#     f.write("#pragma once\n"
#             "int test = 3;")
#     f.close()
#     file_log(os.path.dirname(__file__) + "/test.h")


def file_log(file):
    f = open("Orchestrator.flist", "a")
    f.write(file + "\n")



# main()