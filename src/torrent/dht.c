// The DHT library (third_party/dht, as its author publishes it), asking more nodes at a time and waiting less for each. Most of
// them never answer: with its own 4 at a time and 10 s the first people came after 20 s or not at all, with these after 3.
#define DHT_INFLIGHT_QUERIES 16
#define DHT_SEARCH_RETRANSMIT 1
#include "../../third_party/dht/dht.c"
