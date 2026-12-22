// Local curvature of the self-consistent map on the new clock, evaluated
// at the voltage currently available to the chronological solver.
struct Monitor {
    int count;
    const int *ptr, *idx;
    const double *lambda, *u;
    double onset, release;
    int cadence;
    double *records;
    bool risky(const D& v, const double* weight, const int *phase,
               const double *lut, double limit, double *log) const {
        int weak=0;
        for(int b=0;b<count;++b){
            int p=phase[idx[ptr[b]]];
            if(weight[p]<=weight[p-4])continue;
            double a=0,l1=0,c=0;
            bool flat=false;
            for(int j=ptr[b];j<ptr[b+1];++j){
                double voltage=v[idx[j]];
                if(abs(voltage)>=2.){flat=true;break;}
                int k=min(98,int((voltage+2.)*24.75));
                double slope=(lut[k]-lut[k+1])*24.75;
                if(!(slope>0)){flat=true;break;}
                a+=voltage*u[j]; l1+=abs(u[j]);
                c+=u[j]*u[j]/slope;
            }
            if(flat || c>=weight[p]*lambda[b])continue;
            if(abs(a)<=limit*l1)++weak;
        }
        log[0]++;
        log[1]=max(log[1],double(weak));
        return weak>0;
    }
};
