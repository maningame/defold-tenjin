-- Host run of the cases. Run by test/host.sh.
--   lua host.lua <directory for queue files>

require "tenjin_host"
local cases = require "test.cases"

local passed, failed = cases.run(print, arg[1] or "/tmp")
print(string.format("tenjin %s: %d passed, %d failed", _VERSION, passed, failed))
os.exit(failed == 0 and 0 or 1)
