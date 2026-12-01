/* 完整运行层的实际TLS/MQTT平台宿主；UART反馈和页存储均为合成，绝不访问实物。 */
#define main uplink_reference_main
#include "platform_uplink_host.c"
#undef main
#include "jagonzn_lock_runtime.h"
#include <assert.h>
#include <signal.h>
static volatile sig_atomic_t stopped;
static void stop_host(int unused) { (void)unused;stopped=1; }
typedef struct { unsigned char pages[2][1024]; } host_pages;
static host_pages journal_pages, outbox_pages;
static tl_lock_runtime runtime;
static unsigned sends, pending_wire, wire_command, wire_value, count=40, door_state, local_due;
static uint32_t local_at;
static int page_read(void *p,unsigned page,unsigned char out[1024])
{ if(page>1)return -1; memcpy(out,((host_pages *)p)->pages[page],1024);return 0; }
static int page_erase(void *p,unsigned page)
{ if(page>1)return -1;memset(((host_pages *)p)->pages[page],255,1024);return 0; }
static int page_write(void *p,unsigned page,unsigned offset,const unsigned char *data,size_t size)
{
    size_t i; unsigned char *target;
    if(page>1 || offset>1024 || size>1024-offset)return -1;
    target=((host_pages *)p)->pages[page]+offset;
    for(i=0;i<size;++i){ if((target[i]&data[i])!=data[i])return -1;target[i]=data[i]; }
    return 0;
}
static uint64_t host_clock(void *unused,uint32_t *ticks)
{ struct timeval tv;(void)unused;gettimeofday(&tv,NULL);*ticks=millis();return (uint64_t)tv.tv_sec*1000+tv.tv_usec/1000; }
static int uart_emit(void *unused,const unsigned char *bytes,size_t size)
{
    (void)unused;
    if(size<7 || pending_wire)return -1;
    wire_command=bytes[3];wire_value=wire_command==2 && size>=9?bytes[7]:wire_command==9 && size>=10?bytes[8]:0;pending_wire=1;++sends;
    printf("{\"syntheticUartCommand\":%u,\"sends\":%u}\n",wire_command,sends);fflush(stdout);return 0;
}
static int door_read(unsigned *known,unsigned *door)
{ *known=1;*door=door_state;return 0; }
static void heartbeat(unsigned path,unsigned occurred)
{
    tl_uart_frame frame;unsigned i;uint32_t utc=(uint32_t)time(NULL);
    memset(&frame,0,sizeof(frame));frame.command=1;frame.size=22;
    for(i=0;i<4;++i){frame.payload[i]=(unsigned char)(count>>(i*8));frame.payload[4+i]=(unsigned char)(utc>>(i*8));}
    frame.payload[9]=(unsigned char)(path|occurred<<4);frame.payload[10]=9;frame.payload[21]=21;
    assert(tl_lock_runtime_frame(&runtime,&frame,millis(),1,door_state)>=0);
}
int main(int argc,char **argv)
{
    br_x509_decoder_context decoder;const br_x509_pkey *key;unsigned char der[2048];char token[80];
    FILE *file;size_t size;unsigned port;uint32_t start,last_heartbeat=0;
    tl_runtime_features features;tl_uart_frame reply;
    tl_journal_storage journal={page_read,page_erase,page_write,tl_client_journal_digest,&journal_pages};
    tl_journal_storage outbox={page_read,page_erase,page_write,NULL,&outbox_pages};
    static const tl_transport transport={send_bytes,receive_bytes};
    if(argc!=9)return 90;
    port=(unsigned)strtoul(argv[3],NULL,10);
    if(!port || port>65535 || strlen(argv[4])>64 || strlen(argv[5])>64 || strlen(argv[6])>64 || strlen(argv[7])>64)return 90;
    if(!fgets(token,sizeof(token),stdin))return 90;
    token[strcspn(token,"\r\n")]=0;if(strlen(token)!=64)return 90;
    memcpy(config.token,token,65);memset(token,0,sizeof(token));
    file=fopen(argv[1],"rb");if(!file)return 90;size=fread(der,1,sizeof(der),file);fclose(file);
    br_x509_decoder_init(&decoder,append_dn,NULL);br_x509_decoder_push(&decoder,der,size);key=br_x509_decoder_get_pkey(&decoder);
    if(!key || key->key_type!=BR_KEYTYPE_EC || key->key.ec.qlen!=65)return 90;
    memcpy(config.ca_point,key->key.ec.q,65);strcpy(config.hostname,argv[4]);strcpy(config.project,argv[5]);
    strcpy(config.device,argv[6]);strcpy(config.client_id,argv[7]);config.utc=(uint32_t)time(NULL);config.port=(uint16_t)port;
    if(getrandom(config.entropy,sizeof(config.entropy),0)!=sizeof(config.entropy))return 90;
    config.version=1;config.ready=TL_TEST_CONFIG_READY;start=millis();
    if(tl_client_init(&config,start))return 90;
    memset(&journal_pages,255,sizeof(journal_pages));memset(&outbox_pages,255,sizeof(outbox_pages));
    memset(&features,0,sizeof(features));features.ready=TL_RUNTIME_FEATURE_READY;features.version=1;features.owned_pages=0x544C5034u;
    strncpy(features.model_version,argv[8],32);features.protocol.verified_operations=(1u<<TL_CTL_OPERATION_COUNT)-1;
    features.protocol.delay_min=1;features.protocol.delay_max=60;features.protocol.buzzer_values=3;features.protocol.voices[1]=8;
    if(tl_lock_runtime_init(&runtime,&features,&journal,&outbox,host_clock,uart_emit,NULL) ||
       tl_client_set_command_handler(tl_lock_runtime_command,&runtime) || tl_client_set_door_reader(door_read) ||
       tl_client_set_model_version(argv[8]) || tl_client_set_tick_reader(millis))return 90;
    if(connect_server(argv[2],port))return 91;
    signal(SIGTERM,stop_host);
    while(!stopped && (uint32_t)(millis()-start)<600000u){
        uint32_t now=millis();
        if(!last_heartbeat || (uint32_t)(now-last_heartbeat)>=400){heartbeat(0,0);last_heartbeat=now;}
        if(pending_wire){
            pending_wire=0;
            if(wire_command==2 && wire_value==1){++count;door_state=1;heartbeat(1,1);local_at=now+1500;local_due=1;}
            else {
                memset(&reply,0,sizeof(reply));reply.size=1;
                reply.command=wire_command==9?9:wire_command==10?10:0xA2;reply.payload[0]=wire_command==9?(wire_value?wire_value:5):0;
                assert(tl_lock_runtime_frame(&runtime,&reply,now,1,door_state)>=0);
            }
        }
        if(local_due && (int32_t)(now-local_at)>=0){local_due=0;++count;heartbeat(3,1);}
        tl_lock_runtime_poll(&runtime,now,1,door_state);
        if(tl_client_poll(&transport,now))return 92;
        usleep(1000);
    }
    close(connection);memset(config.token,0,sizeof(config.token));
    printf("{\"synthetic\":true,\"sends\":%u,\"recordsSeen\":%u,\"runtimeErrors\":%u}\n",sends,runtime.records_seen,runtime.errors);
    return runtime.errors?93:0;
}
