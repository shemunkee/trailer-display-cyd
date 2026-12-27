#!/bin/zsh
# Double-click to open Display Setup in your browser (tools/setup_app.py)
cd "${0:A:h}" || exit 1
for python in ~/pio-env/bin/python ~/.platformio/penv/bin/python python3; do
  command -v "$python" >/dev/null && exec "$python" setup_app.py
done
echo "Python 3 isn't installed. See README.md."
