#pragma once
#include <array>
#include <cmath>
#include <algorithm>
namespace sg::beyond {
constexpr double tau=6.2831853071795864769;
constexpr int count=64;
inline double safe(double x,double lo,double hi,double fallback=0) {return std::isfinite(x)?std::clamp(x,lo,hi):fallback;}
struct Matter { double mass=1,size=1,shape=0,density=1,elasticity=1,tension=1,friction=.15,damping=.25,pressure=1,temperature=20,viscosity=.1,gravity=1,porosity=.1,anisotropy=.1,nonlinear=.2,coupling=.2,deformation=.1,position=.25,spread=.5,excitation=.5; bool lock=true; };
struct Mode {double ratio,decay,gain;};
inline Mode mode(const Matter& m,int i) {
 const double n=i+1., k=std::max(.05,m.elasticity*(1+.002*(m.temperature-20))+.25*m.tension);
 const double geom=std::clamp(m.shape,0.,5.); const int a=(int)geom; const double t=geom-a;
 auto geometry=[&](int j){switch(j){case 0:return n;case 1:return std::sqrt(n*(n+1)/2);case 2:return std::pow(n,1.35);case 3:return std::sqrt(n)*(1+.12*(n-1));case 4:return std::pow(n,1.65);default:return std::pow(n,.72);}};
 double ratio=geometry(a)*(1-t)+geometry(a+1)*t;
 ratio*=1+(n-1)*(.006*m.anisotropy+.003*m.deformation*m.gravity+.002*m.nonlinear*m.pressure);
 if(!m.lock) ratio*=std::sqrt(k/(1.25*m.mass*m.density))/m.size;
 const double loss=.2+4*m.damping+2*m.friction+2*m.viscosity+2*m.porosity;
 const double decay=loss*(1+.12*n+ .02*n*n*m.friction)/( (1+.3*m.pressure)*std::sqrt(m.mass*m.size));
 const double gain=(i==0?1.:std::sin(3.141592653589793*n*m.position))*std::exp(-n*(.015+.05*m.porosity))/(std::pow(n,.65+.5*m.viscosity)*std::sqrt(m.mass));
 return {ratio,decay,gain};
}
struct Voice {
 std::array<double,count> phase{},energy{}; double previous=0,gate=0; bool strike=true;
 void reset(){phase.fill(0);energy.fill(0);previous=gate=0;strike=true;}
 std::array<double,2> tick(const Matter& m,double hz,double sr,double force,double sync,int modes,bool sustained) {
  hz=safe(hz,0,sr*.45); force=safe(force,-1,1); sync=safe(sync,0,1); if(sync>0&&gate<=0)strike=true; gate=sync;
  double l=0,r=0,norm=0; modes=std::clamp(modes,1,count);
  for(int j=0;j<modes;++j){auto q=mode(m,j); double f=hz*q.ratio; double fade=std::clamp((.47*sr-f)/(.07*sr),0.,1.);
   phase[j]+=std::min(f/sr,.49); phase[j]-=std::floor(phase[j]);
   double target=sustained?m.excitation:0.; double d=std::exp(-q.decay/sr);
   if(strike)energy[j]=std::max(energy[j],m.excitation);
   energy[j]=std::clamp(energy[j]*d+target*(1-d)+force*.015, -1.,1.);
   double angle=tau*phase[j]+(m.coupling*.15*previous+m.nonlinear*.04*previous*previous)/(j+1.); double y=std::sin(angle)*energy[j]*q.gain*fade;
   double pan=m.spread*((j%2)?1.:-1.)*(j? .65:0.); l+=y*(1-pan);r+=y*(1+pan);norm+=std::abs(q.gain)*fade;
  }
  strike=false; double scale=1./std::max(1.,norm); l*=scale;r*=scale;previous=(l+r)*.5; return {safe(l,-1,1),safe(r,-1,1)};
 }
};
}
