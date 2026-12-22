// DB17 adaptive SCF on a single CUDA device. The time axis remains serial.
// The ABI matches adaptive.solve(mode=5). See ../screen.cpp for the CPU reference.
#include <cuda_runtime.h>
#include <math_constants.h>
#include <cufft.h>
#include <cooperative_groups.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
using namespace std;
using D = vector<double>;
#include "../monitor.hpp"

constexpr int threads = 256;
constexpr int limit = 80;
constexpr double eps = 5.e-6, guard = 1.e-11;
using U64 = unsigned long long;

void checked(cudaError_t code, const char *where) {
    if (code != cudaSuccess)
        throw runtime_error(string(where) + " failed: " + cudaGetErrorString(code));
}
void checked(cufftResult code, const char *where) {
    if (code != CUFFT_SUCCESS)
        throw runtime_error(string(where) + " failed: cuFFT " + to_string(int(code)));
}
#define CHECK(expr) checked((expr), #expr)

struct Memory {
    vector<void *> allocated;
    template<class T> T *reserve(size_t count, const T *src = nullptr) {
        T *dst;
        CHECK(cudaMalloc(&dst, max(count, size_t(1)) * sizeof(T)));
        allocated.push_back(dst);
        if (src && count)
            CHECK(cudaMemcpy(dst, src, count * sizeof(T), cudaMemcpyHostToDevice));
        return dst;
    }
    ~Memory() { for (void *p : allocated) cudaFree(p); }
};
struct Plans {
    cufftHandle forward = 0, reverse = 0;
    void bind(cudaStream_t stream) {
        CHECK(cufftSetStream(forward,stream));
        CHECK(cufftSetStream(reverse,stream));
    }
    ~Plans() {
        if (forward) cufftDestroy(forward);
        if (reverse) cufftDestroy(reverse);
    }
};

// Capture only the fixed full-field pipeline. The convergence checks, clock
// sequence and monitor remain on the host. Both FFT plans and every device
// address in the graph stay alive and fixed for this invocation of monitored.
struct Capture {
    cudaStream_t stream = nullptr;
    cudaGraph_t graph = nullptr;
    bool active = false;
    ~Capture() {
        // End even an invalidated capture before releasing the stream.
        if (active) cudaStreamEndCapture(stream,&graph);
        if (graph) cudaGraphDestroy(graph);
        if (stream) cudaStreamDestroy(stream);
    }
};

struct FieldGraph {
    cudaGraphExec_t exec = nullptr;
    ~FieldGraph() { if (exec) cudaGraphExecDestroy(exec); }

    template<class Enqueue> void build(Plans &plans, Enqueue enqueue) {
        const char *setting = std::getenv("IFCN_CUDA_GRAPH");
        if (setting && std::string(setting) == "0") return;
        try {
            Capture cap;
            CHECK(cudaStreamCreateWithFlags(&cap.stream,cudaStreamNonBlocking));
            plans.bind(cap.stream);
            CHECK(cudaStreamBeginCapture(cap.stream,cudaStreamCaptureModeThreadLocal));
            cap.active = true;
            enqueue(cap.stream);
            cudaError_t end = cudaStreamEndCapture(cap.stream,&cap.graph);
            cap.active = false;
            CHECK(end);
            if (!cap.graph) throw runtime_error("empty FFT capture");
            cudaGraphExec_t instance = nullptr;
#if CUDART_VERSION >= 12000
            CHECK(cudaGraphInstantiate(&instance,cap.graph,0));
#else
            CHECK(cudaGraphInstantiate(&instance,cap.graph,nullptr,nullptr,0));
#endif
            exec = instance;
        } catch (const runtime_error &e) {
            // No solve step has run yet. Discard a failed capture and enqueue
            // normally. Errors during replay propagate to the CUDA error path.
            cudaGetLastError();
            fprintf(stderr,"DB17 CUDA Graph unavailable, using direct CUDA: %s\n",e.what());
        }
        plans.bind(nullptr);
    }
};

thread_local bool graph_used = false;

struct Clock { double w[4]; };
struct Stencil {
    const int *offset;
    const unsigned *entries;
    const double *coefficient;
    // Keep the neighbor order, with one FP64 rounding per multiply-add.
    __device__ double row(int i, const double *q) const {
        double sum = 0;
        #pragma unroll 4
        for (int j = offset[i/32] + (i&31); j < offset[i/32+1]; j += 32) {
            unsigned e = entries[j];
            sum = __fma_rn(coefficient[e & 255u], q[e >> 8], sum);
        }
        return sum;
    }
};

// Pack each source ID and the index of its exact FP64 coefficient in one word.
// The DB17 100-Angstrom stencil has only 53 different nonzero coefficients.
Stencil pack(Memory &m, int n, const int *ptr, const int *cols, const double *val) {
    if (n > (1<<24) || ptr[0] != 0) throw invalid_argument("unsupported stencil shape");
    vector<int> offset{0};
    vector<unsigned> entries;
    vector<double> coeff{0.};
    unordered_map<double, unsigned> index{{0.,0}};
    for (int i=0; i<n; i+=32) {
        int width=0;
        for (int a=i; a<min(i+32,n); ++a) {
            if (ptr[a+1]<ptr[a]) throw invalid_argument("invalid row pointers");
            width=max(width,ptr[a+1]-ptr[a]);
        }
        if (entries.size()+size_t(width)*32 > size_t(numeric_limits<int>::max()))
            throw invalid_argument("packed stencil too large");
        int at=offset.back();
        entries.resize(entries.size()+size_t(32)*width, 0);
        for (int a=i; a<min(i+32,n); ++a) {
            for (int j=ptr[a]; j<ptr[a+1]; ++j) {
                if (cols[j]<0 || cols[j]>=n || !isfinite(val[j]))
                    throw invalid_argument("invalid stencil entry");
                auto item=index.emplace(val[j],unsigned(coeff.size()));
                if (item.second) coeff.push_back(val[j]);
                if (coeff.size()>256) throw invalid_argument("coefficient table exceeds DB17 format");
                entries[at+32*(j-ptr[a])+a-i]=(unsigned(cols[j])<<8)|item.first->second;
            }
        }
        offset.push_back(int(entries.size()));
    }
    return {m.reserve(offset.size(),offset.data()), m.reserve(entries.size(),entries.data()),
            m.reserve(coeff.size(),coeff.data())};
}

struct State {
    int n;
    const int *phase;
    const double *lut;
    double *v, *q, *q0, *b, *target, *r, *fixed, *move;
    __device__ void transfer(int i, Clock wt) const {
        double x=fmin(99.,fmax(0.,(v[i]+2.)*24.75));
        int j=min(98,int(x));
        q[i]=wt.w[phase[i]]*fma(x-j,lut[j+1]-lut[j],lut[j]);
    }
};

__global__ void prepare_step(State a, Clock wt, const double *driver,
                             const double *clock, bool initial) {
    int i=int(blockIdx.x*blockDim.x+threadIdx.x);
    if (i>=a.n) return;
    double b=driver[i];
    if (initial) a.v[i]=0.4*b;
    for (int p=0;p<4;p++) b=fma(clock[4*i+p],wt.w[p],b);
    a.b[i]=b;
    a.transfer(i,wt);
}
__global__ void scatter(int n,const int *idx,const double *q,double *grid) {
    int i=int(blockIdx.x*blockDim.x+threadIdx.x);
    if (i<n) grid[idx[i]]=q[i];
}
__global__ void scale(int n, cufftDoubleComplex *freq, const double *spec) {
    int i=int(blockIdx.x*blockDim.x+threadIdx.x);
    if (i<n) {
        // screen.prepare already divides the real kernel spectrum by h*w.
        double k=spec[i];
        freq[i].x*=k;
        freq[i].y*=k;
    }
}

// IEEE-754 order and integer order agree on finite nonnegative doubles.
__device__ void publish(U64 *dst, double x) {
    atomicMax(dst,static_cast<U64>(__double_as_longlong(isfinite(x)?fabs(x):CUDART_INF)));
}
__device__ void warp_max(U64 *dst, double x) {
    x=isfinite(x)?fabs(x):CUDART_INF;
    for (int mask=16;mask;mask>>=1) x=fmax(x,__shfl_down_sync(0xffffffff,x,mask));
    if (!(threadIdx.x&31)) publish(dst,x);
}
__global__ void residual(State a, const int *idx, const double *grid, U64 *err) {
    int i=int(blockIdx.x*blockDim.x+threadIdx.x);
    double r=0.;
    if (i<a.n) {
        a.target[i]=a.b[i]+grid[idx[i]];
        a.r[i]=r=a.target[i]-a.v[i];
    }
    warp_max(err,r);
}
__global__ void damp(State a, Clock wt) {
    int i=int(blockIdx.x*blockDim.x+threadIdx.x);
    if (i<a.n) {
        a.v[i]=fma(.4,a.r[i],a.v[i]);
        a.transfer(i,wt);
    }
}

struct Scratch {
    U64 maximum[limit+1], phase[12], bound;
};
struct Result {
    int updates;
    double local, bound;
};

// Every lane reads the same charge iterate. A grid barrier precedes each
// decision and each new iterate. No intermediate voltage vector goes to host.
__global__ void relax(State a, Clock wt, Stencil stencil, const double *tails,
                      Scratch *scratch, Result *answer) {
    auto group=cooperative_groups::this_grid();
    int rank=int(group.thread_rank()), stride=int(group.size());
    int iter=0;
    double local;
    for (;;) {
        double worst=0.;
        for (int i=rank;i<a.n;i+=stride) {
            double z=stencil.row(i,a.q);
            if (iter==0) {
                a.q0[i]=a.q[i];
                a.fixed[i]=a.target[i]-z;
            }
            double r=a.fixed[i]+z-a.v[i];
            a.r[i]=r;
            worst=isfinite(r)?fmax(worst,fabs(r)):CUDART_INF;
        }
        warp_max(&scratch->maximum[iter],worst);
        group.sync();
        local=__longlong_as_double(scratch->maximum[iter]);
        if (local<5.e-7 || iter==limit || !isfinite(local)) break;
        for (int i=rank;i<a.n;i+=stride) {
            double step=fma(.8,a.r[i],iter==0?0.:.5*a.move[i]);
            a.move[i]=step;
            a.v[i]+=step;
            a.transfer(i,wt);
        }
        ++iter;
        group.sync();
    }
    if (local<eps) {
        for (int i=2*rank;i<a.n;i+=2*stride) {
            double x=a.q[i]-a.q0[i], y=a.q[i+1]-a.q0[i+1];
            auto m=scratch->phase+3*a.phase[i];
            publish(m,fmax(fabs(x),fabs(y)));
            publish(m+1,.5*fabs(x+y));
            publish(m+2,.5*fabs(x-y));
        }
        group.sync();
        double worst=0.;
        for (int i=rank;i<a.n;i+=stride) {
            double s=fabs(a.r[i]);
            for (int p=0;p<4;++p) {
                auto m=scratch->phase+3*p;
                auto t=tails+12*i+3*p;
                double scalar=t[0]*__longlong_as_double(m[0]);
                double paired=t[1]*__longlong_as_double(m[1])+t[2]*__longlong_as_double(m[2]);
                s+=fmin(scalar,paired);
            }
            worst=isfinite(s)?fmax(worst,s):CUDART_INF;
        }
        warp_max(&scratch->bound,worst);
        group.sync();
    }
    if (rank==0)
        *answer={iter,local,local<eps?__longlong_as_double(scratch->bound)+guard:CUDART_INF};
}
} // namespace

// Same-thread status for iFCN. Keep the original solver ABI for benchmarks.
extern "C" int db17_graph_used() { return graph_used ? 1 : 0; }

// Only the adaptive paired solver is provided. CPU handles clock chronology
// and the original window monitor. Caller owns all host arrays and zeroes logs.
// For [start,stop), out is local. The schedule, stats and logs keep their
// original time base. seed contains the state after step start-1, including
// all molecules. No additional drive or clock ramp occurs at a restart.
extern "C" int monitored_range(int mode, int audit, int full_prefix, int n, int h, int w, int steps,
    const int *idx, const double *spec, const int *phase, const double *lut,
    const int *rows, const int *cols, const double *values, const double *tails,
    const double *drivers, const int *words, const double *weights, const double *clock,
    double *out, double *stats,
    int blocks, const int *offsets, const int *members, const double *lambda,
    const double *eig, double onset, double release, int cadence, double *logs,
    int start, int stop, const double *seed) {
    graph_used = false;
    try {
        if (start<0 || start>=stop || stop>steps || (start && (!seed || words[start-1]<0)))
            throw invalid_argument("invalid solve range or missing prior state");
        if (mode!=5 || n<=0 || n%2 || steps<=0 || w<=0 || h<=0 ||
            1LL*h*w>numeric_limits<int>::max() || 1LL*h*(w/2+1)>numeric_limits<int>::max())
            throw invalid_argument("expected mode=5 and a valid paired layout");
        for (int i=0;i<n;++i)
            if (phase[i]<0 || phase[i]>3 || phase[i]!=phase[i^1] || idx[i]<0 ||
                idx[i]>=h*w || (i && idx[i]<=idx[i-1]))
                throw invalid_argument("invalid DB17 phase or location");
        int device;
        CHECK(cudaGetDevice(&device));
        cudaDeviceProp props{};
        CHECK(cudaGetDeviceProperties(&props,device));
        if (!props.cooperativeLaunch) throw runtime_error("cooperative launch required");
        int resident;
        CHECK(cudaOccupancyMaxActiveBlocksPerMultiprocessor(&resident,relax,threads,0));
        int batch=(n+threads-1)/threads;
        int groups=min(batch,resident*props.multiProcessorCount);
        if (groups<1) throw runtime_error("insufficient resources for cooperative iteration");
        Monitor monitor{blocks,offsets,members,lambda,eig,onset,release,cadence,logs};
        D history(n);
        Memory m;
        Plans fft;
        CHECK(cufftPlan2d(&fft.forward,h,w,CUFFT_D2Z));
        CHECK(cufftPlan2d(&fft.reverse,h,w,CUFFT_Z2D));
        int nf=h*(w/2+1);
        auto grid=m.reserve<double>(size_t(h)*w);
        auto freq=m.reserve<cufftDoubleComplex>(nf);
        auto spectrum=m.reserve(nf,spec);
        auto location=m.reserve(n,idx);
        auto c=m.reserve(4*n,clock);
        auto deviceTails=m.reserve(12*n,tails);
        auto maxerr=m.reserve<U64>(1);
        auto scratch=m.reserve<Scratch>(1);
        auto answer=m.reserve<Result>(1);
        auto stencil=pack(m,n,rows,cols,values);
        auto array=[&](){return m.reserve<double>(n);};
        State a{n,m.reserve(n,phase),m.reserve(100,lut),
                array(),array(),array(),array(),array(),array(),array(),array()};
        auto driver=array();
        auto enqueue_full=[&](cudaStream_t stream) {
            CHECK(cudaMemsetAsync(grid,0,size_t(h)*w*sizeof(double),stream));
            scatter<<<batch,threads,0,stream>>>(n,location,a.q,grid);
            CHECK(cudaGetLastError());
            CHECK(cufftExecD2Z(fft.forward,grid,freq));
            scale<<<(nf-1)/threads+1,threads,0,stream>>>(nf,freq,spectrum);
            CHECK(cudaGetLastError());
            CHECK(cufftExecZ2D(fft.reverse,freq,grid));
            CHECK(cudaMemsetAsync(maxerr,0,sizeof(U64),stream));
            residual<<<batch,threads,0,stream>>>(a,location,grid,maxerr);
            CHECK(cudaGetLastError());
        };
        FieldGraph field;
        field.build(fft,enqueue_full);
        auto full=[&]() {
            // Replay on the same stream as prepare_step, damp and relax.
            // The synchronous scalar read completes the residual reduction.
            if (field.exec) CHECK(cudaGraphLaunch(field.exec,nullptr));
            else enqueue_full(nullptr);
            double err;
            CHECK(cudaMemcpy(&err,maxerr,sizeof(err),cudaMemcpyDeviceToHost));
            return err;
        };
        auto read_voltage=[&]() {
            CHECK(cudaMemcpy(history.data(),a.v,n*sizeof(double),cudaMemcpyDeviceToHost));
        };
        if (start) {
            copy(seed,seed+n,history.begin());
            CHECK(cudaMemcpy(a.v,seed,n*sizeof(double),cudaMemcpyHostToDevice));
            CHECK(cudaMemcpy(driver,drivers+size_t(n)*words[start-1],n*sizeof(double),
                             cudaMemcpyHostToDevice));
        }
        for (int t=start;t<stop;++t) {
            const double *wt=weights+4*t;
            double *s=stats+7*t, *log=logs+4*t;
            double *dest=out+size_t(t-start)*n;
            if (t && words[t]==words[t-1] && equal(wt,wt+4,wt-4)) {
                copy(history.begin(),history.end(),dest);
                s[5]=s[-2]; s[6]=s[-1];
                continue;
            }
            if (words[t]<0) throw invalid_argument("invalid input word");
            if (!t || words[t]!=words[t-1])
                CHECK(cudaMemcpy(driver,drivers+size_t(n)*words[t],n*sizeof(double),
                                 cudaMemcpyHostToDevice));
            Clock weight{{wt[0],wt[1],wt[2],wt[3]}};
            bool protect=t && monitor.risky(history,wt,phase,lut,onset,log);
            prepare_step<<<batch,threads>>>(a,weight,driver,c,t==0);
            CHECK(cudaGetLastError());
            for (int k=0;;++k) {
                if (k>12000) return t+1;
                ++s[0];
                double err=full();
                if (!isfinite(err)) return t+1;
                if (err<eps) {s[5]=s[6]=err; break;}
                if (protect && cadence>0 && k && k%cadence==0) {
                    read_voltage();
                    protect=monitor.risky(history,wt,phase,lut,release,log);
                }
                if (protect) ++log[2];
                if (t<full_prefix || protect) {
                    damp<<<batch,threads>>>(a,weight);
                    CHECK(cudaGetLastError());
                    continue;
                }
                CHECK(cudaMemsetAsync(scratch,0,sizeof(Scratch)));
                void *args[]={&a,&weight,&stencil,&deviceTails,&scratch,&answer};
                CHECK(cudaLaunchCooperativeKernel((const void*)relax,dim3(groups),
                                                  dim3(threads),args,0,nullptr));
                Result result;
                CHECK(cudaMemcpy(&result,answer,sizeof(result),cudaMemcpyDeviceToHost));
                if (!isfinite(result.local)) return t+1;
                s[1]+=result.updates;
                if (result.local>=eps) continue;
                ++s[2];
                if (!(result.bound<eps)) continue;
                ++s[3];
                s[5]=result.bound;
                if (audit) {
                    ++s[4];
                    s[6]=full();
                    if (!(s[6]<=s[5])) return -(t+2);
                } else s[6]=numeric_limits<double>::quiet_NaN();
                break;
            }
            read_voltage();
            copy(history.begin(),history.end(),dest);
        }
        graph_used = field.exec != nullptr;
        return 0;
    } catch (const exception &error) {
        fprintf(stderr,"DB17 CUDA: %s\n",error.what());
        return -1;
    }
}

extern "C" int monitored(int mode, int audit, int full_prefix, int n, int h, int w, int steps,
    const int *idx, const double *spec, const int *phase, const double *lut,
    const int *rows, const int *cols, const double *values, const double *tails,
    const double *drivers, const int *words, const double *weights, const double *clock,
    double *out, double *stats,
    int blocks, const int *offsets, const int *members, const double *lambda,
    const double *eig, double onset, double release, int cadence, double *logs) {
    return monitored_range(mode,audit,full_prefix,n,h,w,steps,idx,spec,phase,lut,rows,cols,
        values,tails,drivers,words,weights,clock,out,stats,blocks,offsets,members,lambda,
        eig,onset,release,cadence,logs,0,steps,nullptr);
}
