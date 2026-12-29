#include "trial_gpu.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <numeric>
#include <random>
#include <vector>
using namespace std;

struct Edge { int u,v,p; };

// An independent reference based on a plain wall, for small random DAGs.
// Compute actual Manhattan length from edges rather than signed degrees.
static void reference(int n, int k, const int *s, const vector<Edge> &edges, long long *out) {
    vector<int> wall(n), x(n), y(n);
    for (int a : {0,1}) {
        fill(wall.begin(),wall.end(),0);
        const int *q=s+a*4*n;
        const int *other=a?x.data():s+5*n;
        vector<int> &loc=a?y:x;
        for (int i=0;i<n;++i) {
            int v=q[i], l=other[q[2*n+v]], r=other[q[3*n+v]];
            assert(l>=0 && l<=r && r<n);
            int next=*max_element(wall.begin()+l,wall.begin()+r+1);
            loc[v]=max(i<k?i:0,next);
            fill(wall.begin()+l,wall.begin()+r+1,loc[v]+1);
        }
        out[a]=1+*max_element(loc.begin(),loc.end());
    }
    out[2]=0;
    for (Edge e:edges) {
        assert(x[e.v]>=x[e.u] && y[e.v]>=y[e.u]);
        out[2]+=(x[e.v]-x[e.u])+(y[e.v]-y[e.u]);
    }
}

static void check(int n,int k,int count,const vector<int> &deg,const vector<int> &slots,
                  const vector<long long> &ref) {
    vector<long long> actual(ref.size(),-1);
    auto t=chrono::steady_clock::now();
    int result=trial_gpu(n,k,count,deg.data(),slots.data(),actual.data());
    double sec=chrono::duration<double>(chrono::steady_clock::now()-t).count();
    assert(result==0);
    for (int i=0;i<3*count;++i) if (ref[i]!=actual[i]) {
        fprintf(stderr,"Mismatch n=%d slot=%d field=%d expected %lld got %lld\n",
                n,i/3,i%3,ref[i],actual[i]);
        abort();
    }
    printf("PASS n=%d inputs=%d candidates=%d first=(%lld,%lld,%lld) elapsed=%.4f s\n",
           n,k,count,actual[0],actual[1],actual[2],sec);
    fflush(stdout);
}

static void random_case(int n,int k,int count,mt19937 &rng) {
    vector<int> slots(8*n*count), deg(n);
    vector<long long> ref(3*count);
    vector<Edge> edges;
    vector<int> order(n);
    iota(order.begin(),order.end(),0);
    // Generate fanin/fanout up to 2 with mutually exclusive ports.
    for (int j=k; j<n; j+=k) {
        int m=min(k,n-j);
        shuffle(order.begin()+j-k,order.begin()+j,rng);
        for (int i=0;i<m;++i) {
            edges.push_back({order[j-k+i],j+i,0});
            if (k>1 && (rng()%3)) edges.push_back({order[j-k+(i+1)%k],j+i,1});
        }
    }
    for (auto e:edges) {--deg[e.u]; ++deg[e.v];}
    for (int id=0;id<count;++id) {
        int *s=slots.data()+id*8*n;
        for (int a:{0,1}) {
            int *q=s+4*n*a;
            iota(q,q+n,0);
            for (int j=0;j<n;j+=k) shuffle(q+j,q+min(j+k,n),rng);
            if (a) reverse_copy(s,s+k,q);
            for (int i=0;i<n;++i) q[n+q[i]]=i;
            iota(q+2*n,q+3*n,0);
            iota(q+3*n,q+4*n,0);
        }
        for (auto e:edges) {
            int p=e.p^(id%2);
            s[(4*p+2)*n+e.v]=e.u;
            s[(4*(1-p)+3)*n+e.u]=e.v;
        }
        reference(n,k,s,edges,ref.data()+3*id);
    }
    check(n,k,count,deg,slots,ref);
}

// Analytic closed-form case with Theta(n^2) total interval length and wire.
// The huge intervals are checked without any quadratic wall traversal.
static void stress(int n,int count) {
    int h=n/2;
    vector<int> slots(8*n*count),deg(n);
    vector<long long> ref(3*count);
    for (int i=0;i<h;++i) {deg[i]=-1; deg[i+h]=1;}
    for (int j=0;j<count;++j) {
        int *s=slots.data()+8*n*j;
        for (int i=0;i<8;++i) iota(s+i*n,s+(i+1)*n,0);
        for (int i=0;i<h;++i) {
            s[2*n+h+i]=i;
            s[7*n+i]=i+h;
        }
        ref[3*j]=h+1;
        ref[3*j+1]=h+1;
        ref[3*j+2]=1LL*h*(h+1);
    }
    check(n,1,count,deg,slots,ref);
}

// Also check a DAG in which every source is a primary input. For 2h nodes
// with reversed input order, join each input i to node 2h-1-i, each starting
// horizontally. Every output spans a common rank in the first pass, so
// x[i]=i. Outputs have y=h, inputs y=h-1-i. An odd last node extends the
// last output one track down and right. This exercises huge fan-in-free DAGs.
static void reversed_matching(int n, int count) {
    int h=n/2, odd=n%2;
    vector<int> slots(8*n*count),deg(n);
    vector<long long> ref(3*count);
    for (int i=0;i<h;++i) {deg[i]=-1; deg[i+h]=1;}
    if (odd) {--deg[2*h-1]; ++deg[2*h];}
    for (int j=0;j<count;++j) {
        int *s=slots.data()+8*n*j;
        for (int i=0;i<8;++i) iota(s+i*n,s+(i+1)*n,0);
        reverse(s+4*n,s+4*n+h);
        reverse(s+5*n,s+5*n+h);
        for (int i=0;i<h;++i) {
            s[2*n+h+i]=h-1-i;
            s[7*n+i]=2*h-1-i;
        }
        if (odd) {
            s[2*n+2*h]=2*h-1;
            s[7*n+2*h-1]=2*h;
        }
        ref[3*j]=n;
        ref[3*j+1]=h+1+odd;
        ref[3*j+2]=1LL*h*(h+1)+1LL*h*(h-1)/2+2*odd;
    }
    check(n,h,count,deg,slots,ref);
}
int main() {
    mt19937 rng(3);
    for (int n:{2,3,31,32,33,511,512,513,8192,16383,16384,16385,32769})
        random_case(n,min(n-1,min(137,n/3+1)),n==33?65:5,rng);
    random_case(8255,8254,4,rng);
    stress(2000,3);
    stress(140001,3);
    // No external netlists. Up to 2 candidates at target geometry (75 MiB).
    stress(580667,2);
    reversed_matching(1024,3);
    reversed_matching(1025,3);
    reversed_matching(580667,2);
}
