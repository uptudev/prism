#!/bin/sh
cmake -B build -S . 
cmake --build build
echo "Build finished!"
