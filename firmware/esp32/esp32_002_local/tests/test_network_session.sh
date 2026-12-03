#!/bin/sh
set -eu
# Superset, not replacement evidence: the new harness includes the ORIGINAL
# test_network_session.c unchanged and executes its complete main first, then
# candidate-specific checks. The target script never calls this entry (no recursion).
exec sh "$(dirname "$0")/test_provision_session.sh"
