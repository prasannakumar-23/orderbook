#!/bin/bash
# Mutation check of the tests: each mutant is a deliberate bug in the book; the tests must fail on every one.
cd "$(dirname "$0")"
H=include/order_book.h; cp $H /tmp/ob_orig.h
n=0; caught=0
m() { # description, old, new
  n=$((n+1)); python3 - "$2" "$3" <<'PY'
import sys
s=open('include/order_book.h').read(); old,new=sys.argv[1],sys.argv[2]
assert s.count(old)>=1, "pattern missing: "+old
open('include/order_book.h','w').write(s.replace(old,new,1))
PY
  if [ $? -ne 0 ]; then echo "M$n SKIP (pattern missing) $1"; cp /tmp/ob_orig.h $H; return; fi
  if g++ -std=c++17 -O1 -Iinclude tests/tests.cpp -o /tmp/ob_mut 2>/dev/null && timeout 120 /tmp/ob_mut >/dev/null 2>&1; then
    echo "M$n SURVIVED  $1"
  else echo "M$n caught    $1"; caught=$((caught+1)); fi
  cp /tmp/ob_orig.h $H
}
m "buy crosses at equal-or-worse price"   "side == Side::Buy ? best > price : best < price" "side == Side::Buy ? best >= price : best <= price"
m "sell crosses at equal price too wrong side"  ": best < price) break;" ": best <= price) break;"
m "fill takes the larger quantity"         "qty < maker.qty ? qty : maker.qty" "qty > maker.qty ? qty : maker.qty"
m "trade at taker price, not maker price"  "onTrade(Trade{lv.head, id, best, fill})" "onTrade(Trade{lv.head, id, price, fill})"
m "queue head moves backwards"             "else lv.head = o.next;" "else lv.head = o.prev;"
m "new orders join the front of a queue"   "else { orders_[lv.tail].next = id; o.prev = lv.tail; }
        lv.tail = id;" "else { orders_[lv.head].prev = id; o.next = lv.head; lv.head = id; }
        if (false) lv.tail = id;"
m "reduce forgets level quantity"          "levels_[o.side][o.price].qty -= (o.qty - newQty);" ""
m "cancel forgets level quantity"          "levels_[o.side][o.price].qty -= o.qty;
        unlink" "unlink"
m "emptied level keeps its bit"            "if (!l0[p >> 6]) l1" "if (false) l1"
m "bit cleared with level not empty"       "if (lv.head == kNil) bits_[s].clear(price);" "bits_[s].clear(price);"
m "reduce accepts a larger quantity"       "if (newQty > o.qty) return Status::BadQty;" ""
m "duplicate ids accepted"                 "if (orders_[id].live) return Status::DuplicateId;" ""
m "order count not decremented"            "lv.count--;" ""
m "highest() uses wrong bit"               "return w * 64 + 63 - __builtin_clzll(l0[w]);" "return w * 64 + __builtin_ctzll(l0[w]);"
m "above() skips a word"                   "q = (w + 1) * 64;" "q = (w + 2) * 64;"
m "depth walks the wrong direction"        "s == 0 ? bits_[s].below(p, p) : bits_[s].above(p, p)" "s == 0 ? bits_[s].above(p, p) : bits_[s].below(p, p)"
m "replace keeps time priority path broken (no cancel)" "cancel(id);
        return add" "return add"
m "price 65536 accepted"             "if (price >= kPriceLevels) return Status::BadPrice;
        if (qty == 0)" "if (price > kPriceLevels) return Status::BadPrice;
        if (qty == 0)"
m "rest remaining qty not added to level"  "lv.tail = id; lv.qty += qty;" "lv.tail = id;"
cp /tmp/ob_orig.h $H
echo "$caught/$n mutants caught"
