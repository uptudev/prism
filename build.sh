#!/bin/sh
cmake -B build -S . -DCMAKE_POLICY_VERSION_MINIMUM=3.5 
cmake --build build
echo "Build finished!"
