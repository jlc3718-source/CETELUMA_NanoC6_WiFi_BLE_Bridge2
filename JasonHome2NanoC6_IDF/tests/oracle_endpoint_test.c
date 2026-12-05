#include "oracle_endpoint_parse.h"
#include <assert.h>
int main(void){
    char out[JH2_ENDPOINT_CAP]={0};uint64_t revision=0;
    assert(jh2_endpoint_parse("product=jason-home-2-oracle-endpoint\nrevision=1\nendpoint=https://141.148.12.165/jason-home-2\n",&revision,out));
    assert(revision==1&&!strcmp(out,"https://141.148.12.165/jason-home-2"));
    assert(jh2_endpoint_parse("product=jason-home-2-oracle-endpoint\nrevision=2\nendpoint=https://example.org/jason-home-2\n",&revision,out));
    const char *bad[]={
        "http://example.org/jason-home-2","https://user@example.org/jason-home-2","https://example.org:443/jason-home-2",
        "https://example.org/jason-home-2/","https://example.org/jason-home-2?x","https://example.org/jason-home-2#x",
        "https://example.org/jason-home-2\nhttps://other.org","https://-x.example/jason-home-2","https://x..example/jason-home-2",
        "https:///jason-home-2","https://example.org/other","https://example.org\\evil/jason-home-2"
    };
    for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++)assert(!jh2_endpoint_url_valid(bad[i]));
    assert(!jh2_endpoint_parse("product=jason-home-2-nanoc6\nrevision=1\nendpoint=https://example.org/jason-home-2\n",&revision,out));
    assert(!jh2_endpoint_parse("product=jason-home-2-oracle-endpoint\nrevision=01\nendpoint=https://example.org/jason-home-2\n",&revision,out));
    assert(!jh2_endpoint_parse("product=jason-home-2-oracle-endpoint\nrevision=1\nendpoint=https://example.org/jason-home-2\nextra=x\n",&revision,out));
    puts("DYNAMIC_ENDPOINT_PARSER_TEST_PASS");
}
