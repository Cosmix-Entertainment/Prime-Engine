python Orchestrator.py
cmake -S . -B cmake-build-debug
cmake --build cmake-build-debug
python Orchestrator_clean_up.py
python run.py