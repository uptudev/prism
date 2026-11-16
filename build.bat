@echo OFF
cd /d "%~dp0"
cmake -B build -S .

if %errorlevel% neq 0 (
    echo Configuration failed!
    pause
    exit /b %errorlevel%
)

cmake --build build --config Release --parallel

if %errorlevel% neq 0 (
    echo Build failed!
    pause
    exit /b %errorlevel%
)

echo Build completed successfully!
