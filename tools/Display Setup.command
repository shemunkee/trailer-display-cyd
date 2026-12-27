#!/bin/zsh
# Double-click to open Display Setup in your browser (tools/setup_app.py)
cd "${0:A:h}" || exit 1

# After Quit, closes this Terminal window and no other
close_window() {
  [[ $TERM_PROGRAM == Apple_Terminal ]] || return
  # Finished windows can have the same tty, so find the one that's still running
  local id=$(osascript - "$TTY" 2>/dev/null <<'END'
on run argv
  tell application "Terminal"
    repeat with w in (every window)
      try
        if (count of tabs of w) is 1 and tty of tab 1 of w is (item 1 of argv) and busy of tab 1 of w then return id of w
      end try
    end repeat
  end tell
end run
END
)
  [[ $id == <-> ]] || return
  # Closed once this script has ended, so Terminal doesn't ask about a running process
  nohup osascript -e 'delay 1' -e "tell application \"Terminal\" to close (every window whose id is $id)" >/dev/null 2>&1 &!
}

for python in ~/pio-env/bin/python ~/.platformio/penv/bin/python python3; do
  if command -v "$python" >/dev/null; then
    "$python" setup_app.py && close_window  # after an error the window stays, so it can be read
    exit
  fi
done
echo "Python 3 isn't installed. See README.md."
