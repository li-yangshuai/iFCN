// Full-field FFT and fixed-near SCF. The screening variants change only
// whether the last full convolution has to be evaluated. SI voltages.
#include <algorithm>
#include <cmath>
#include <vector>
#include <cstdint>
#include <limits>
#include <new>
using namespace std;
using D = vector<double>;
extern "C" { // Minimal declarations for the FFTW3 double-precision ABI.
    typedef struct fftw_plan_s *Plan;
    Plan fftw_plan_dft_r2c_2d(int,int,double*,double (*)[2],unsigned);
    Plan fftw_plan_dft_c2r_2d(int,int,double (*)[2],double*,unsigned);
    void fftw_execute(const Plan);
    void fftw_destroy_plan(Plan);
}

struct Field {
    int n, h, w;
    const int *idx;
    const double *spec;
    D grid, freq;
    Plan fwd, rev;
    Field(int n,int h,int w,const int *idx,const double *spec):
        n(n),h(h),w(w),idx(idx),spec(spec),grid(h*w),freq(2*h*(w/2+1)){
        auto buf=reinterpret_cast<double (*)[2]>(freq.data());
        fwd=fftw_plan_dft_r2c_2d(h,w,grid.data(),buf,64);
        rev=fftw_plan_dft_c2r_2d(h,w,buf,grid.data(),64);
    }
    ~Field(){if (fwd) fftw_destroy_plan(fwd); if (rev) fftw_destroy_plan(rev);}
    void multiply(const D& q,D& v){
        fill(grid.begin(),grid.end(),0.);
        for(int j=0;j<n;++j)grid[idx[j]]=q[j];
        fftw_execute(fwd);
        for(int j=0;j<int(freq.size())/2;++j){
            freq[2*j]*=spec[j]; freq[2*j+1]*=spec[j];
        }
        fftw_execute(rev);
        for(int j=0;j<n;++j)v[j]=grid[idx[j]];
    }
};


constexpr double eps = 5.e-6, guard = 1.e-11;
struct Stencil {
    const int *ptr, *cols;
    const double *value;
    double row(int i, const D& q) const {
        double x=0;
        for(int j=ptr[i];j<ptr[i+1];++j)x+=value[j]*q[cols[j]];
        return x;
    }
};
// Each phase has three norms: scalar, common and differential. Both
// enclosures are valid separately, so we can take the tighter per phase.
double envelope(int mode,const D& q,const D& q0,const D& local,
                const int *phase,const double *tails){
    double m[4][3]={};
    for(int j=0;j<int(q.size());j+=2){
        double a=q[j]-q0[j], b=q[j+1]-q0[j+1];
        auto &m0=m[phase[j]];
        m0[0]=max(m0[0],max(abs(a),abs(b)));
        m0[1]=max(m0[1],0.5*abs(a+b));
        m0[2]=max(m0[2],0.5*abs(a-b));
    }
    double worst=0;
    for(int i=0;i<int(q.size());++i){
        double s=abs(local[i]);
        for(int p=0;p<4;++p){
            auto t=tails+12*i+3*p;
            double bound=t[0]*m[p][0];
            if(mode>=3)bound=min(bound,t[1]*m[p][1]+t[2]*m[p][2]);
            s+=bound;
        }
        worst=max(worst,s);
        if(worst>=eps-guard)break;
    }
    return worst+guard;
}

// run: 0 full FFT, 1 frozen far field + unconditional FFT, 2 scalar phase
// test, 3 pair+phase test. Audit repeats each omitted check with a real FFT.
#include "monitor.hpp"
static int simulate(int mode,int audit,int full_prefix,int n,int h,int w,int steps,
    const int*idx,const double*spec,const int*phase,const double*lut,
    const int*rows,const int*cols,const double*values,const double*tails,
    const double*drivers,const int*words,const double*weights,const double*clock,
    double*out,double*stats,const Monitor *monitor) try {
    Field field(n,h,w,idx,spec);
    if(!field.fwd || !field.rev)return -1;
    Stencil near{rows,cols,values};
    const bool inertial=mode==4 || mode==5;
    if(inertial)mode=mode==4?1:3;
    D v(n),q(n),q0(n),r(n),global(n),fixed(n),b(n),move(n);
    for(int t=0;t<steps;++t){
        const double* wt=weights+t*4;
        auto s=stats+t*7;
        auto dr=drivers+n*words[t];
        if(t && words[t]==words[t-1] && equal(wt,wt+4,wt-4)){
            copy(v.begin(),v.end(),out+t*n);
            s[5]=stats[(t-1)*7+5]; s[6]=stats[(t-1)*7+6];
            continue;
        }
        for(int i=0;i<n;++i){
            if(t==0)v[i]=0.4*dr[i];
            b[i]=dr[i];
            for(int p=0;p<4;++p)b[i]+=clock[4*i+p]*wt[p];
        }
        auto transfer=[&](){
            for(int i=0;i<n;++i){
                double x=clamp((v[i]+2.)*24.75,0.,99.);
                int j=min(98,int(x));
                q[i]=wt[phase[i]]*(lut[j]+(x-j)*(lut[j+1]-lut[j]));
            }
        };
        auto exact=[&](){
            field.multiply(q,global);
            double worst=0;
            for(int i=0;i<n;++i){
                r[i]=b[i]+global[i]-v[i];
                worst=max(worst,abs(r[i]));
            }
            return worst;
        };
        transfer();
        auto log=monitor?monitor->records+t*4:nullptr;
        bool protect=monitor && t>0 && monitor->risky(v,wt,phase,lut,monitor->onset,log);
        for(int k=0;;++k){
            if(k>12000)return t+1;
            s[0]++;
            double err=exact();
            if(!isfinite(err))return t+1;
            if(err<eps){
                s[5]=err; s[6]=err; break;
            }
            if(protect && monitor->cadence>0 && k>0 && k%monitor->cadence==0)
                protect=monitor->risky(v,wt,phase,lut,monitor->release,log);
            if(protect)log[2]++;
            if(mode==0 || t<full_prefix || protect){
                for(int i=0;i<n;++i)v[i]+=0.4*r[i];
                transfer();
                continue;
            }
            if(mode>=2)q0=q;
            for(int i=0;i<n;++i)fixed[i]=b[i]+global[i]-near.row(i,q);
            double local=0;
            for(int j=0;j<=80;++j){
                local=0;
                for(int i=0;i<n;++i){
                    r[i]=fixed[i]+near.row(i,q)-v[i];
                    local=max(local,abs(r[i]));
                }
                if(local<5.e-7 || j==80)break;
                if(inertial){
                    for(int i=0;i<n;++i){
                        move[i]=.8*r[i]+(j==0?0.:.5*move[i]);
                        v[i]+=move[i];
                    }
                }else for(int i=0;i<n;++i)v[i]+=0.4*r[i];
                transfer();
                s[1]++;
            }
            if(mode>=2 && local<eps){
                s[2]++;
                double worst=envelope(mode,q,q0,r,phase,tails);
                if(worst<eps){
                    s[3]++;
                    s[5]=worst;
                    if(audit){
                        s[4]++;
                        s[6]=exact();
                        if(!(s[6]<=worst))return -(t+2);
                    }else s[6]=numeric_limits<double>::quiet_NaN();
                    break;
                }
            }
        }
        copy(v.begin(),v.end(),out+t*n);
    }
    return 0;
} catch (const std::bad_alloc&) {
    // Keep allocation failures inside C++, including calls made through ctypes.
    return -1;
}

extern "C" int run(int mode,int audit,int full_prefix,int n,int h,int w,int steps,
    const int*idx,const double*spec,const int*phase,const double*lut,
    const int*rows,const int*cols,const double*values,const double*tails,
    const double*drivers,const int*words,const double*weights,const double*clock,
    double*out,double*stats){
    return simulate(mode,audit,full_prefix,n,h,w,steps,idx,spec,phase,lut,rows,cols,values,tails,drivers,words,weights,clock,out,stats,nullptr);
}

extern "C" int monitored(int mode,int audit,int full_prefix,int n,int h,int w,int steps,
    const int*idx,const double*spec,const int*phase,const double*lut,
    const int*rows,const int*cols,const double*values,const double*tails,
    const double*drivers,const int*words,const double*weights,const double*clock,
    double*out,double*stats,
    int blocks, const int*offsets, const int *members, const double *lambda,
    const double *eig, double onset,double release,int cadence,double *logs){
    Monitor m{blocks,offsets,members,lambda,eig,onset,release,cadence,logs};
    return simulate(mode,audit,full_prefix,n,h,w,steps,idx,spec,phase,lut,rows,cols,values,tails,drivers,words,weights,clock,out,stats,&m);
}
