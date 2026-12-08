#!/usr/bin/env bash
#
# Puts into the development Vault of docker/compose.yml what the integration
# tests look for: two secrets, a policy that can read them and nothing else,
# and an AppRole to reach them with.
#
# Then it prints the lines to export. The AppRole part matters: a token is the
# easy case, and AppRole is what a service actually uses, so it is the one
# worth having a test for.
#
#   docker compose -f docker/compose.yml up -d
#   eval "$(docker/seed-vault.sh --export)"
#   ctest --test-dir build -L integration --output-on-failure

set -eu

VAULT_ADDR="${MQTTW_TEST_VAULT_ADDR:-http://127.0.0.1:8300}"
VAULT_TOKEN="${MQTTW_TEST_VAULT_TOKEN:-mqttw-test-root}"
SECRET_ID_FILE="${MQTTW_TEST_VAULT_SECRET_ID_FILE:-${TMPDIR:-/tmp}/mqttw-test-secret-id}"
EXPORT_ONLY=0

[ "${1:-}" = "--export" ] && EXPORT_ONLY=1

say() { [ "$EXPORT_ONLY" -eq 1 ] || printf '%s\n' "$*"; }

api() {
    local method="$1" path="$2"
    shift 2
    curl -fsS -X "$method" -H "X-Vault-Token: $VAULT_TOKEN" "$VAULT_ADDR/v1/$path" "$@"
}

field() { python3 -c "import json,sys; print(json.load(sys.stdin)['data']['$1'])"; }

for _ in $(seq 1 30); do
    if curl -fsS "$VAULT_ADDR/v1/sys/health" > /dev/null 2>&1; then break; fi
    sleep 1
done
curl -fsS "$VAULT_ADDR/v1/sys/health" > /dev/null || {
    echo "no Vault at $VAULT_ADDR; is docker compose up?" >&2
    exit 1
}

say "Vault at $VAULT_ADDR"

# The secret the tests read, and one with no username in it, so that "the file
# keeps its own username" has something to prove it against.
api POST secret/data/mqtt/broker \
    -d '{"data":{"username":"sensor-from-vault","password":"s3cret-from-vault"}}' > /dev/null
api POST secret/data/mqtt/password-only \
    -d '{"data":{"password":"only-a-password"}}' > /dev/null
say "  secret/mqtt/broker and secret/mqtt/password-only written"

# Already enabled on a second run, which is not an error worth stopping for.
api POST sys/auth/approle -d '{"type":"approle"}' > /dev/null 2>&1 || true

api PUT sys/policies/acl/mqtt-reader \
    --data-binary '{"policy":"path \"secret/data/mqtt/*\" { capabilities = [\"read\"] }"}' > /dev/null
api POST auth/approle/role/mqtt-client \
    -d '{"token_policies":"mqtt-reader","token_ttl":"10m","token_max_ttl":"30m"}' > /dev/null

role_id="$(api GET auth/approle/role/mqtt-client/role-id | field role_id)"
secret_id="$(api POST auth/approle/role/mqtt-client/secret-id | field secret_id)"

# A secret_id belongs on disk and not in an environment variable: anything that
# can read /proc can read the environment of a process.
umask 077
printf '%s\n' "$secret_id" > "$SECRET_ID_FILE"
say "  approle mqtt-client, secret_id in $SECRET_ID_FILE"
say ""

cat <<EXPORTS
export MQTTW_HOST=127.0.0.1
export MQTTW_PORT=18830
export MQTTW_TEST_VAULT_ADDR=$VAULT_ADDR
export MQTTW_TEST_VAULT_TOKEN=$VAULT_TOKEN
export MQTTW_TEST_VAULT_ROLE_ID=$role_id
export MQTTW_TEST_VAULT_SECRET_ID_FILE=$SECRET_ID_FILE
EXPORTS
