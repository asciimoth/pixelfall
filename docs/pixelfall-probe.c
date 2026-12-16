/*
 * pixelfall   |   Replication cost and replay probe
 * cc -std=c17 -O3 -Wall -Wextra -Wpedantic pixelfall-probe.c -lzstd -o probe
 * ./probe
 * ./probe --cpu   # optional single-threaded, one or five separate rooms
 *
 * Synthetic experiment. No LAN or game performance claims. A host and
 * four replicas share one scene. There are no sockets, rigid bodies, player
 * controllers, clock sync, input uplink or workers. Bytes are counted at
 * the application layer. Tick delays are synthetic, never elapsed wall time.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#include <time.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

enum { W=640, H=384, N=W*H, PLAYERS=5, PEERS=4, HZ=60, STEPS=600,
       HISTORY=3, HEADER=12, EDIT_BYTES=6, FRAME_BYTES=8+PLAYERS*EDIT_BYTES+8,
       MAX_PACKET=HEADER+HISTORY*FRAME_BYTES, SLACK=12 };
enum { AIR, WALL, SAND, WATER, SMOKE, WOOD, FIRE, ERASE };
typedef uint8_t Byte;
typedef struct { Byte grid[N], moved[N]; } World;
typedef struct { Byte data[FRAME_BYTES]; } Frame;
typedef struct { Byte data[MAX_PACKET]; size_t n; } Packet;
typedef struct {
    World world;
    Frame frames[STEPS+1];
    Byte ready[STEPS+1];
    int next, repair_at, repair_end, losses, repaired, misses, max_late, compared;
} Client;
static World host;
static Client clients[PEERS];
static Frame logbook[STEPS+1];
static Packet inbox[PEERS][STEPS+SLACK][2];
static Byte baseline[N], diff[N], verify[N], packed[ZSTD_COMPRESSBOUND(N)];

static void require(int ok, const char *why) {
    if (!ok) { fprintf(stderr, "FAIL %s\n", why); exit(1); }
}
static uint32_t mix(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    return x ^ (x >> 16);
}
static void put(Byte *dst, uint64_t v, int len) {
    for (int i=0;i<len;++i) dst[i]=(Byte)(v>>(8*i));
}
static uint64_t get(const Byte *src, int len) {
    uint64_t v=0;
    for (int i=0;i<len;++i) v |= (uint64_t)src[i] << (8*i);
    return v;
}
static uint64_t digest(const World *w) {
    /* Diagnostic only. Scratch flags are cleared before every step. */
    uint64_t h=UINT64_C(14695981039346656037);
    for (int i=0;i<N;i+=8) {
        h ^= get(w->grid+i,8);
        h *= UINT64_C(1099511628211);
    }
    return h;
}
static void init(World *w,int scene) {
    memset(w,0,sizeof *w);
    for (int y=0;y<H;++y) for (int x=0;x<W;++x) {
        if (x==0 || x==W-1 || y==0 || y==H-1)
            w->grid[y*W+x]=WALL;
        else if (y%74<4 && y>60 && (x+41*(y/74))%161<120)
            w->grid[y*W+x]=WOOD;
        else if (scene==2 && y<H*3/4) {
            uint32_t r=mix((uint32_t)(y*W+x)+17u)%10u;
            w->grid[y*W+x]=r<3?SAND:r<6?WATER:r==6?SMOKE:AIR;
        }
    }
}
static void make_frame(Frame *f,int tick,int busy) {
    put(f->data,(uint64_t)tick,8);
    for (int i=0;i<PLAYERS;++i) {
        uint32_t a=mix((uint32_t)(tick/12)*731u+13u*(uint32_t)i);
        int x=busy?30+i*121+(int)(a%90):W/2;
        int y=busy?35+(int)((a>>8)%310):20;
        int r=busy?16:3;
        static const Byte tool[]={SAND,WATER,SMOKE,FIRE,ERASE};
        int mat=busy?tool[(i+tick/12)%PLAYERS]:(i==0?WATER:AIR);
        if (busy && tick%12==0) { mat=ERASE; r=29; }
        Byte *p=f->data+8+EDIT_BYTES*i;
        put(p,(unsigned)x,2); put(p+2,(unsigned)y,2); p[4]=(Byte)r; p[5]=(Byte)mat;
    }
}
static void apply(World *w, const Byte *p) {
    int x=(int)get(p,2), y=(int)get(p+2,2), r=p[4], mat=p[5];
    if (mat==AIR) return;
    require(x>=0 && x<W && y>=0 && y<H && r<=32 && mat<=ERASE,"edit");
    for (int dy=-r;dy<=r;++dy) for (int dx=-r;dx<=r;++dx) {
        int u=x+dx,v=y+dy;
        if (u<1 || u>=W-1 || v<1 || v>=H-1 || dx*dx+dy*dy>r*r) continue;
        int j=v*W+u;
        if (mat==ERASE) w->grid[j]=AIR;
        else if (w->grid[j]==AIR) w->grid[j]=(Byte)mat;
    }
}
static int move_cell(World *w, int i, int j) {
    Byte a=w->grid[i], b=w->grid[j];
    if (b!=AIR && !(a==SAND && b==WATER && !w->moved[j])) return 0;
    w->grid[j]=a; w->grid[i]=b;
    w->moved[i]=w->moved[j]=1;
    return 1;
}
static uint64_t step(World *w, const Frame *f) {
    uint32_t t=(uint32_t)get(f->data,8);
    for (int a=0;a<PLAYERS;++a) apply(w,f->data+8+a*EDIT_BYTES);
    memset(w->moved,0,N);
    for (int y=H-2;y>0;--y) for (int k=1;k<W-1;++k) {
        int i=y*W+((t&1u)?k:W-1-k);
        Byte m=w->grid[i];
        if (m==AIR || m==WALL || m==WOOD || w->moved[i]) continue;
        uint32_t u=mix(t*0x9e3779b9u+(uint32_t)i);
        int d=(u&1u)?1:-1;
        if (m==FIRE) {
            static const int off[]={1,-1,W,-W};
            int j=i+off[(u>>2)&3u];
            if (w->grid[j]==WOOD) { w->grid[j]=FIRE; w->moved[j]=1; }
            if (w->grid[j]==WATER || u%19u==0) { w->grid[i]=SMOKE; continue; }
        }
        if (m==SMOKE && u%71u==0) { w->grid[i]=AIR; continue; }
        int dy=(m==SMOKE || m==FIRE)?-W:W;
        if (move_cell(w,i,i+dy) || move_cell(w,i,i+dy+d) ||
            move_cell(w,i,i+dy-d)) continue;
        if (m!=SAND && !move_cell(w,i,i+d)) (void)move_cell(w,i,i-d);
    }
    return digest(w);
}
/* One 12-byte application header, then up to three consecutive sealed frames. */
static Packet packet(int t) {
    Packet p={0};
    int n=t<HISTORY?t:HISTORY;
    put(p.data,1,4); put(p.data+4,(unsigned)t,4); put(p.data+8,(unsigned)n,4);
    p.n=HEADER;
    for (int a=0;a<n;++a) {
        memcpy(p.data+p.n,logbook[t-a].data,FRAME_BYTES);
        p.n+=FRAME_BYTES;
    }
    return p;
}
static void receive(Client *c,const Packet *p) {
    if (!p->n) return;
    unsigned count=(unsigned)get(p->data+8,4);
    require(get(p->data,4)==1 && count>=1 && count<=HISTORY &&
            p->n==HEADER+count*FRAME_BYTES,"packet");
    for (unsigned j=0;j<count;++j) {
        const Byte *q=p->data+HEADER+j*FRAME_BYTES;
        uint64_t t=get(q,8);
        require(t>=1 && t<=STEPS,"tick range");
        if (c->ready[t]) require(!memcmp(c->frames[t].data,q,FRAME_BYTES),"conflict");
        memcpy(c->frames[t].data,q,FRAME_BYTES);
        c->ready[t]=1;
    }
}
static void progress(Client *c,int now,int sent,int blackout) {
    if (!blackout && c->repair_at && now>=c->repair_at) {
        /* Ideal reply for frames already sealed at request time. */
        for (int t=c->next;t<=c->repair_end && !c->ready[t];++t) {
            c->frames[t]=logbook[t]; c->ready[t]=1; ++c->repaired;
        }
        c->repair_at=0;
    }
    while (c->next<=sent && c->ready[c->next]) {
        int t=c->next++;
        uint64_t h=step(&c->world,&c->frames[t]);
        require(h==get(c->frames[t].data+FRAME_BYTES-8,8),"replica hash");
        ++c->compared;
        int late=now-(t+2);
        if (late>0) ++c->misses;
        if (late>c->max_late) c->max_late=late;
    }
    if (c->next<=sent && !c->repair_at && now>=c->next+2) {
        c->repair_at=now+1;
        c->repair_end=sent;
    }
}
static int compare_size(const void *a,const void *b) {
    size_t x=*(const size_t *)a,y=*(const size_t *)b;
    return (x>y)-(x<y);
}
static size_t encoded(const Byte *src) {
    size_t z=ZSTD_compress(packed,sizeof packed,src,N,1);
    require(!ZSTD_isError(z),"zstd encode");
    require(ZSTD_decompress(verify,N,packed,z)==N && !memcmp(src,verify,N),"roundtrip");
    return z;
}
static void run(int scene) {
    static const char *labels[]={"stream","brushes","churn"};
    memset(inbox,0,sizeof inbox);
    memset(clients,0,sizeof clients);
    init(&host,scene);
    for (int a=0;a<PEERS;++a) { clients[a].next=1; init(&clients[a].world,scene); }
    memcpy(baseline,host.grid,N);
    size_t changes=0,total=0,commands=0,sizes[STEPS/2],full=0;
    int samples=0;
    for (int now=1;now<STEPS+SLACK-2;++now) {
        if (now<=STEPS) {
            Frame *f=&logbook[now];
            make_frame(f,now,scene>0);
            uint64_t h=step(&host,f);
            put(f->data+FRAME_BYTES-8,h,8);
            if (now%2==0) {
                for (int j=0;j<N;++j) {
                    diff[j]=baseline[j]^host.grid[j];
                    changes+=diff[j]!=0;
                }
                size_t x=encoded(diff), k=encoded(host.grid);
                sizes[samples++]=x<k?x:k;
                total+=sizes[samples-1]; full+=k;
                memcpy(baseline,host.grid,N);
            }
            Packet p=packet(now);
            commands+=p.n;
            for (int a=0;a<PEERS;++a) {
                uint32_t r=mix(12671u*(unsigned)now+17623u*(unsigned)a);
                if (r%100u<2 || (a==0 && now>=250 && now<=253)) {
                    ++clients[a].losses; continue;
                }
                int slow=(r>>16)%5u==0;
                inbox[a][now+1+slow][slow]=p;
            }
        }
        for (int a=0;a<PEERS;++a) {
            for (int j=0;j<2;++j) receive(&clients[a],&inbox[a][now][j]);
            progress(&clients[a],now,now<STEPS?now:STEPS,a==0 && now>=250 && now<=253);
        }
    }
    qsort(sizes,(size_t)samples,sizeof *sizes,compare_size);
    double mbit=PEERS*8.0*HZ/STEPS/1000000.0;
    printf("\n%s    grid %dx%d    host + %d replicas    %d ticks\n",
           labels[scene],W,H,PEERS,STEPS);
    printf("changed mean %.1f cells (%.3f%%) per 30 Hz sample\n",
           (double)changes/samples,100.0*changes/samples/N);
    printf("zstd full only %.4f Mbit/s    min(full,xor) %.4f Mbit/s\n",
           full*mbit,total*mbit);
    printf("min per sample/peer: mean %.1f B   p95 %zu B   peak %zu B\n",
           (double)total/samples,sizes[(samples*95+99)/100-1],sizes[samples-1]);
    printf("frames x3 %.4f Mbit/s    largest packet %d B\n",commands*mbit,MAX_PACKET);
    for (int a=0;a<PEERS;++a) {
        Client *c=&clients[a];
        require(c->compared==STEPS && !memcmp(c->world.grid,host.grid,N),"incomplete replay");
        printf("peer %d: %d checked, %d lost packets, %d repaired frames, "
               "%d late frames, max lateness %d tick(s)\n",a+1,c->compared,c->losses,
               c->repaired,c->misses,c->max_late);
    }
    printf("final digest %016" PRIx64 "\n",digest(&host));
}
static uint64_t ns(void) {
    struct timespec v;
#if defined(CLOCK_MONOTONIC)
    require(clock_gettime(CLOCK_MONOTONIC,&v)==0,"timer");
#else
    require(timespec_get(&v,TIME_UTC)==TIME_UTC,"timer");
#endif
    return (uint64_t)v.tv_sec*UINT64_C(1000000000)+(uint64_t)v.tv_nsec;
}
static void cpu(int rooms) {
    static World w[PLAYERS];
    size_t samples[STEPS];
    uint64_t check=0;
    for (int j=0;j<rooms;++j) init(&w[j],2);
    for (int t=1;t<=STEPS;++t) {
        Frame f={0};
        make_frame(&f,t,1);
        uint64_t begin=ns();
        for (int j=0;j<rooms;++j) {
            Frame local=f;
            /* Same five inputs in both tests. Each isolated room has one tool. */
            if (rooms>1) for (int k=0;k<PLAYERS;++k)
                if (k!=j) local.data[8+EDIT_BYTES*k+5]=AIR;
            check=check*31u+step(&w[j],&local);
        }
        uint64_t end=ns();
        require(end>=begin,"timer moved backwards");
        samples[t-1]=(size_t)(end-begin);
    }
    qsort(samples,STEPS,sizeof *samples,compare_size);
    printf("%d room(s)    p50 %.3f ms    p95 %.3f ms    p99 %.3f ms    check %016" PRIx64 "\n",
           rooms,samples[STEPS/2-1]/1e6,samples[STEPS*95/100-1]/1e6,
           samples[STEPS*99/100-1]/1e6,check);
}
int main(int argc,char **argv) {
    if (argc==2 && strcmp(argv[1],"--cpu")==0) {
        puts("Synthetic grid + digest, full scan, 600 steps, one worker, no networking");
        cpu(1); cpu(PLAYERS); return 0;
    }
    require(argc==1,"usage: probe [--cpu]");
    printf("pixelfall synthetic probe / zstd %s / aggregate host payload only\n",
           ZSTD_versionString());
    run(0); run(1); run(2);
    return 0;
}
