#!/bin/zsh
# Create a disposable PFS3 HDF and run the long allocation/data stress test.
#
#   zsh tests/stress.sh [--driver PATH] [--image PATH] [--out PATH]
#                        [--size SIZE] [stress.py options]
set -u

SCRIPT_DIR=${0:A:h}
REPO=${SCRIPT_DIR:h}
. $SCRIPT_DIR/builddir.sh
DRIVER=$DEFAULT_DRIVER
BASE=$TEST_BUILD_DIR/stress-base.hdf
OUT=$TEST_BUILD_DIR/stress.hdf
SIZE=256Mi
CREATE_BASE=1
typeset -a STRESS_ARGS
STRESS_ARGS=()

while [ $# -gt 0 ]; do
  case $1 in
    --driver) DRIVER=$2; shift 2;;
    --image)  BASE=$2; CREATE_BASE=0; shift 2;;
    --out)    OUT=$2; shift 2;;
    --size)   SIZE=$2; shift 2;;
    *)        STRESS_ARGS+=("$1"); shift;;
  esac
done

command -v rdbtool >/dev/null || { echo "rdbtool (amitools) not on PATH"; exit 2; }
command -v amifuse >/dev/null || { echo "amifuse not on PATH"; exit 2; }
[ -x "$DRIVER" ] || { echo "driver not found/executable: $DRIVER"; exit 2; }

ensure_builddir
mkdir -p "${BASE:h}" "${OUT:h}"
if [ $CREATE_BASE -eq 1 ]; then
  echo "creating stress base image $BASE ($SIZE) ..."
  rdbtool -f "$BASE" create "size=$SIZE" + init \
    + add name=DH0 size=95% dostype=0x50465303 >/dev/null || {
      echo "rdbtool failed to create $BASE"; exit 1; }
elif [ ! -f "$BASE" ]; then
  echo "base image not found: $BASE"
  exit 2
fi

if [ "${BASE:A}" = "${OUT:A}" ]; then
  echo "input and output image must be different: ${BASE:A}"
  exit 2
fi

echo "cloning $BASE to disposable image $OUT ..."
/bin/cp -c "$BASE" "$OUT" 2>/dev/null || /bin/cp "$BASE" "$OUT" || exit 1

echo "formatting disposable DH0 ..."
FI_CMD=none python3 "$SCRIPT_DIR/fi.py" format "$OUT" DH0 STRESS \
  --driver "$DRIVER" 2>&1 | /usr/bin/grep -qi "Format complete" || {
    echo "format failed; output retained at $OUT"
    exit 1
  }

python3 "$SCRIPT_DIR/stress.py" "$OUT" --driver "$DRIVER" \
  "${STRESS_ARGS[@]}"
rc=$?
if [ $rc -ne 0 ]; then
  echo "stress failed; output retained at $OUT"
fi
exit $rc
