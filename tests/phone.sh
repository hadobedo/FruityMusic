#!/bin/sh
set -e
W=$(cd "$(dirname "$0")/.." && pwd); B=$W/tests/build; SDK=${FRUITBASKET:-$W/FruitBasket}/sdk/runtime
APP=$W/phone/app.c
mkdir -p "$B"
cc -std=gnu11 -O1 -Wall -Wextra -Werror -I"$W/phone" -o "$B/gs_test" "$W/tests/gs_test.c"
"$B/gs_test"
cc -std=gnu11 -O1 -Wall -Wno-unused-function -Wno-unused-but-set-variable -Wno-misleading-indentation -Wno-format-truncation -I"$W/phone" -I"$W/phone/build" -I"$SDK" \
   -DAPP_C="\"$APP\"" -o "$B/phone_gs_test" "$W/tests/phone_gs_test.c" -lpthread
"$B/phone_gs_test"
