import os

def main():
    if os.path.exists("Orchestrator.flist"):
        with open("Orchestrator.flist", "r") as file:
            for line in file:
                os.remove(line.strip())

        os.remove("Orchestrator.flist")

main()


