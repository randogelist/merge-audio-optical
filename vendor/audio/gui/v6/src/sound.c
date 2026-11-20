/* Native C adaptation of the outbound Fraktalfaktur v0.3.36 sonification:
   src/visual_sonification.hpp and the Sound FX pages in src/amp_native.cpp.
   XY400 supplies three coefficient maps as the three channels of a signature. */
#include "sound.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#define CONTROL(group,name,value) {name,group,0,100,value}
const SoundControl sound_controls[SOUND_CONTROL_COUNT]={
    CONTROL("Master","Volume",65),
    CONTROL("Output","Sensitivity",50),CONTROL("Output","Pitch",50),
    CONTROL("Output","Texture",50),CONTROL("Output","Sustain",75),
    CONTROL("Input","Lane change",50),CONTROL("Input","Common level",0),
    CONTROL("Input","Lane contrast",0),CONTROL("Input","Edge motion",0),
    CONTROL("Dynamics","Noise Gate",50),CONTROL("Dynamics","Impact Curve",50),
    CONTROL("Dynamics","Attack",0),CONTROL("Dynamics","Pitch Kick",0),
    CONTROL("Spatial","Local Focus",30),CONTROL("Spatial","Stereo Split",50),
    CONTROL("Spatial","Height Pitch",40),CONTROL("Spatial","Local Hits",35),
    CONTROL("Local","Cell Voices",65),CONTROL("Local","Hotspot Bias",40),
    CONTROL("Local","Edge Spark",45),CONTROL("Local","Pitch Spread",55),
    CONTROL("Detail","Subcell Focus",65),CONTROL("Detail","Flow Pitch",60),
    CONTROL("Detail","Sharp Attack",55),CONTROL("Detail","Flow Stereo",55),
    CONTROL("Effects","Ping Echo",0),CONTROL("Effects","Wide Chorus",0),
    CONTROL("Effects","Warm Drive",0),CONTROL("Effects","Rhythm Pulse",0),
    CONTROL("Cuts","Fast Gate",0),CONTROL("Cuts","Edge Snap",0),
    CONTROL("Cuts","Bit Crush",0),CONTROL("Cuts","Sample Hold",0)
};
#undef CONTROL

static double clamp(double x,double lo,double hi) { return x<lo?lo:x>hi?hi:x; }
static double sensitivity_gain(double x) {return pow(5.,2.*x-1.);}
static double pitch_multiplier(double x) {return exp2(2.*x-1.);}
static double gate_multiplier(double x) {return pow(16.,2.*x-1.);}
static double impact_power(double x) {return exp2(4.*x-2.);}

void sound_default(SoundSettings *s)
{
    for(unsigned i=0;i<SOUND_CONTROL_COUNT;++i) s->value[i]=sound_controls[i].initial;
}
void sound_format_value(unsigned id,unsigned value,char *out,size_t capacity)
{
    if(!out || !capacity) return;
    if(id>=SOUND_CONTROL_COUNT){out[0]=0;return;}
    value=value>100?100:value;
    double u=.01*value;
    if(id==SOUND_SENSITIVITY) snprintf(out,capacity,"%.2fx",sensitivity_gain(u));
    else if(id==SOUND_PITCH) snprintf(out,capacity,"%.2fx",pitch_multiplier(u));
    else if(id>=SOUND_RGB && id<=SOUND_EDGES) snprintf(out,capacity,"%.2fx",2.*u);
    else if(id==SOUND_NOISE_GATE) snprintf(out,capacity,"%.2fx",gate_multiplier(u));
    else if(id==SOUND_IMPACT_CURVE) snprintf(out,capacity,"^%.2f",impact_power(u));
    else snprintf(out,capacity,"%u%%",value);
}

enum { kGridW=48,kGridH=27,kGridSize=kGridW*kGridH,kLocalCols=8,kLocalRows=3,
       kLocalCount=SOUND_CELLS,kSamplesPerCell=(kGridW/kLocalCols)*(kGridH/kLocalRows),
       kDetailW=3,kDetailH=3,kDetailCols=kGridW/kDetailW,kDetailRows=kGridH/kDetailH,
       kDetailCount=kDetailCols*kDetailRows,kDetailSamples=kDetailW*kDetailH };
typedef struct { double rgb,luminance,chroma,edges; } InputMix;
typedef struct { double gate,snap,attack,pitchKick; } Dynamics;
typedef struct { double focus,width,heightPitch,hits; } Spatial;
typedef struct { double voices,contrast,spark,spread; } Micro;
typedef struct { double subcell,flowPitch,impact,flowPan; } Precision;

static SoundSignature signature(const int16_t coeff[3][64])
{
    SoundSignature s={.valid=1};
    /* Range fixed across frames and operators. Zero maps to 128; companding
       preserves the sign and keeps low-amplitude difference coefficients audible.
       Nearest-neighbor resampling retains 64 measured sites per plane. */
    uint8_t rgb[64][3];
    for(unsigned i=0;i<64;i++) for(unsigned c=0;c<3;c++){
        double normalized=asinh(coeff[c][i]/8.)/4.85209129348869; /* asinh(512/8) */
        rgb[i][c]=(uint8_t)lround(127.5+127.5*clamp(normalized,-1.,1.));
    }
    for(unsigned y=0;y<kGridH;y++) for(unsigned x=0;x<kGridW;x++){
        unsigned row=((2*y+1)*8)/(2*kGridH),col=((2*x+1)*8)/(2*kGridW);
        memcpy(&s.rgb[3*(y*kGridW+x)],rgb[8*row+col],3);
    }
    return s;
}
static double luminance(const SoundSignature *s,int x,int y)
{
    const uint8_t *p=&s->rgb[3*(y*kGridW+x)];
    return .2126*p[0]+.7152*p[1]+.0722*p[2];
}
static double activity_from_rms(double motion,double gate,double span,double exponent)
{
    double a=clamp((motion-gate)/span,0.,1.);
    return exponent==1.?a:pow(a,exponent);
}
static SoundNote compare(const SoundSignature *previous,const SoundSignature *next,
                         double sensitivity,InputMix input,Dynamics dynamics,
                         Spatial spatial,Micro micro,Precision precision)
{
    SoundNote note={.frequency=220.,.brightness=.5,.leftFrequency=220.,.rightFrequency=220.};
    if(!previous->valid || !next->valid) return note;
    double sumSquares=0., luminanceSquares=0.,chromaSquares=0.,edgeSquares=0.;
    double sumWeights=0., sumPosition=0., red=0.,green=0.,blue=0.,brightness=0.;
    int edgePairs=0;
    const bool microEnabled=(micro.voices>0. && spatial.width>0.);
    const bool precisionEnabled=microEnabled &&
        (precision.subcell>0. || precision.flowPitch>0. ||
         precision.impact>0. || precision.flowPan>0.);
    const bool localEnabled=(spatial.focus>0. || spatial.width>0. || microEnabled);
    double cellEnergy[kLocalCount]={0}, cellContour[kLocalCount]={0};
    double localRGB[kLocalCount]={0}, localLuma[kLocalCount]={0}, localChroma[kLocalCount]={0}, localEdges[kLocalCount]={0};
    int localEdgePairs[kLocalCount]={0};
    // Spatially finer input evidence; each subcell is exactly nine image
    // signature samples. Muted visual channels cannot excite these bins.
    double subcellEnergy[kDetailCount]={0};
    for(int i=0;i<kGridSize;++i){
        const size_t k=(size_t)(3*i);
        const double dr=(double)(next->rgb[k])-previous->rgb[k];
        const double dg=(double)(next->rgb[k+1])-previous->rgb[k+1];
        const double db=(double)(next->rgb[k+2])-previous->rgb[k+2];
        const double d2=dr*dr+dg*dg+db*db;
        const double weight=sqrt(d2);
        sumSquares+=d2;
        const int localId=localEnabled?
            ((i/kGridW)/(kGridH/kLocalRows))*kLocalCols+
            ((i%kGridW)/(kGridW/kLocalCols)):0;
        const int detailId=precisionEnabled?
            ((i/kGridW)/kDetailH)*kDetailCols+(i%kGridW)/kDetailW:0;
        if(precisionEnabled && input.rgb>0.)
            subcellEnergy[(size_t)(detailId)]+=
                clamp(input.rgb,0.,2.)*d2/3.;
        if(localEnabled && input.rgb>0.)localRGB[(size_t)(localId)]+=d2;
        // Brightness isolates common-channel variation. Chroma isolates
        // opponent-channel variation. All channels compare *two images*;
        // a static high-contrast image always produces exact silence.
        if(input.luminance>0.){
            const double dy=.2126*dr+.7152*dg+.0722*db;
            luminanceSquares+=dy*dy;
            if(localEnabled)localLuma[(size_t)(localId)]+=dy*dy;
            if(precisionEnabled)subcellEnergy[(size_t)(detailId)]+=
                clamp(input.luminance,0.,2.)*dy*dy;
        }
        if(input.chroma>0.){
            const double rg=dr-dg,gb=dg-db,br=db-dr;
            const double chromaEnergy=(rg*rg+gb*gb+br*br)/6.;
            chromaSquares+=chromaEnergy;
            if(localEnabled)localChroma[(size_t)(localId)]+=chromaEnergy;
            if(precisionEnabled)subcellEnergy[(size_t)(detailId)]+=
                clamp(input.chroma,0.,2.)*chromaEnergy;
        }
        if(input.edges>0. || (microEnabled && micro.spark>0.)){
            // Temporal change of spatial gradients, not static edge density.
            // Horizontal and vertical neighbors yield an input that reacts
            // to evolving contours but not uniform-frame brightness shifts.
            const int x=i%kGridW,y=i/kGridW;
            if(x){
                const size_t j=k-3;
                const double nr=(double)(next->rgb[j])-previous->rgb[j];
                const double ng=(double)(next->rgb[j+1])-previous->rgb[j+1];
                const double nb=(double)(next->rgb[j+2])-previous->rgb[j+2];
                const double edgeEnergy=(dr-nr)*(dr-nr)+(dg-ng)*(dg-ng)+(db-nb)*(db-nb);
                edgeSquares+=edgeEnergy;
                ++edgePairs;
                if(precisionEnabled && input.edges>0.)
                    subcellEnergy[(size_t)(detailId)]+=
                        clamp(input.edges,0.,2.)*edgeEnergy/3.;
                if(localEnabled){
                    localEdges[(size_t)(localId)]+=edgeEnergy;
                    ++localEdgePairs[(size_t)(localId)];
                    // A moving contour belongs to BOTH adjacent local cells;
                    // without this, a uniform tile has no visible onset in
                    // its own cell when its border falls exactly on the grid.
                    if(microEnabled && x%(kGridW/kLocalCols)==0){
                        const size_t neighbor=(size_t)(localId-1);
                        localEdges[neighbor]+=edgeEnergy;
                        ++localEdgePairs[neighbor];
                    }
                }
            }
            if(y){
                const size_t j=k-3*kGridW;
                const double nr=(double)(next->rgb[j])-previous->rgb[j];
                const double ng=(double)(next->rgb[j+1])-previous->rgb[j+1];
                const double nb=(double)(next->rgb[j+2])-previous->rgb[j+2];
                const double edgeEnergy=(dr-nr)*(dr-nr)+(dg-ng)*(dg-ng)+(db-nb)*(db-nb);
                edgeSquares+=edgeEnergy;
                ++edgePairs;
                if(precisionEnabled && input.edges>0.)
                    subcellEnergy[(size_t)(detailId)]+=
                        clamp(input.edges,0.,2.)*edgeEnergy/3.;
                if(localEnabled){
                    localEdges[(size_t)(localId)]+=edgeEnergy;
                    ++localEdgePairs[(size_t)(localId)];
                    if(microEnabled && y%(kGridH/kLocalRows)==0){
                        const size_t neighbor=(size_t)(localId-kLocalCols);
                        localEdges[neighbor]+=edgeEnergy;
                        ++localEdgePairs[neighbor];
                    }
                }
            }
        }
        sumWeights+=weight;
        sumPosition+=weight*(((double)(i%kGridW)+.5)/kGridW);
        red+=weight*next->rgb[k];green+=weight*next->rgb[k+1];blue+=weight*next->rgb[k+2];
        brightness+=weight*(next->rgb[k]+next->rgb[k+1]+next->rgb[k+2]);
    }
    // Flow estimates use the symmetric average of old/new luminance
    // gradients and temporal luminance difference (regularized Lucas-Kanade).
    // The ridge prevents a flat cell or one-dimensional edge from producing
    // infinite/unreliable motion. The confidence suppresses flat-field noise.
    if(precisionEnabled && (precision.flowPitch>0. || precision.flowPan>0.)){
        double xx[kLocalCount]={0}, xy[kLocalCount]={0}, yy[kLocalCount]={0}, xt[kLocalCount]={0}, yt[kLocalCount]={0};
        for(int y=1;y+1<kGridH;++y)for(int x=1;x+1<kGridW;++x){
            const size_t c=(size_t)(
                (y/(kGridH/kLocalRows))*kLocalCols+x/(kGridW/kLocalCols));
            const double dx=.25*(luminance(previous,x+1,y)-luminance(previous,x-1,y)+
                                  luminance(next,x+1,y)-luminance(next,x-1,y));
            const double dy=.25*(luminance(previous,x,y+1)-luminance(previous,x,y-1)+
                                  luminance(next,x,y+1)-luminance(next,x,y-1));
            const double dt=luminance(next,x,y)-luminance(previous,x,y);
            xx[c]+=dx*dx;xy[c]+=dx*dy;yy[c]+=dy*dy;
            xt[c]+=dx*dt;yt[c]+=dy*dt;
        }
        for(int cell=0;cell<kLocalCount;++cell){
            const size_t c=(size_t)(cell);
            const double texture=xx[c]+yy[c];
            const double ridge=250.+.04*texture;
            const double a=xx[c]+ridge,d=yy[c]+ridge;
            const double determinant=a*d-xy[c]*xy[c];
            const double confidence=texture/(texture+5000.);
            if(determinant>0.){
                const double vx=(xy[c]*yt[c]-d*xt[c])/determinant;
                const double vy=(xy[c]*xt[c]-a*yt[c])/determinant;
                note.microFlowX[c]=clamp(vx/1.5,-1.,1.)*confidence;
                note.microFlowY[c]=clamp(vy/1.5,-1.,1.)*confidence;
                note.microSteer[c]=clamp(precision.flowPan,0.,1.)*note.microFlowX[c];
            }
        }
    }
    const double rms=sqrt(sumSquares/(3.*kGridSize*255.*255.));
    // The RGB-only defaults preserve the original level *exactly*.
    // Independent input gains are additive energies; all zero => silence.
    // Input energy is never normalized by the current frame, so static
    // regions and small perturbations cannot be spuriously amplified.
    const double mixedRms=sqrt((
        clamp(input.rgb,0.,2.)*sumSquares/(3.*kGridSize) +
        clamp(input.luminance,0.,2.)*luminanceSquares/kGridSize +
        clamp(input.chroma,0.,2.)*chromaSquares/kGridSize +
        (edgePairs?clamp(input.edges,0.,2.)*edgeSquares/(3.*edgePairs):0.)
    )/(255.*255.));
    // Locality is computed from independent cells, without replacing the
    // global RMS baseline. Uniform movement remains equally audible.
    double effectiveRms=mixedRms;
    double leftRms=0.,rightRms=0.,leftHeight=.5,rightHeight=.5;
    if(localEnabled){
        double maxCell=0.,leftE=0.,rightE=0.;
        double leftPeak=-1.,rightPeak=-1.;
        for(int cell=0;cell<kLocalCount;++cell){
            const size_t c=(size_t)(cell);
            const double energy=(
                clamp(input.rgb,0.,2.)*localRGB[c]/(3.*kSamplesPerCell) +
                clamp(input.luminance,0.,2.)*localLuma[c]/kSamplesPerCell +
                clamp(input.chroma,0.,2.)*localChroma[c]/kSamplesPerCell +
                (localEdgePairs[c]?clamp(input.edges,0.,2.)*localEdges[c]/
                  (3.*localEdgePairs[c]):0.));
            cellEnergy[c]=energy;
            if(localEdgePairs[c])cellContour[c]=sqrt(localEdges[c]/(3.*localEdgePairs[c]))/255.;
            maxCell=fmax(maxCell,energy);
            if(cell%kLocalCols < kLocalCols/2){
                leftE+=energy;
                if(energy>leftPeak){
                    leftPeak=energy;
                    leftHeight=((double)(cell/kLocalCols)+.5)/kLocalRows;
                }
            }else{
                rightE+=energy;
                if(energy>rightPeak){
                    rightPeak=energy;
                    rightHeight=((double)(cell/kLocalCols)+.5)/kLocalRows;
                }
            }
        }
        const double peak=sqrt(maxCell)/255.;
        const double focus=clamp(spatial.focus,0.,1.);
        effectiveRms=fmax(mixedRms,(1.-focus)*mixedRms+focus*.8*peak);
        leftRms=sqrt(leftE/(kLocalCount/2))/255.;
        rightRms=sqrt(rightE/(kLocalCount/2))/255.;
    }
    note.rms=rms;
    const double safeSensitivity=clamp(sensitivity,.2,5.);
    const double gate=.0006*gate_multiplier(dynamics.gate)/sqrt(safeSensitivity);
    const double span=.065/safeSensitivity;
    const double exponent=impact_power(dynamics.snap);
    note.activity=activity_from_rms(effectiveRms,gate,span,exponent);
    note.level=.28*pow(note.activity,.65);
    if(spatial.width>0.){
        const double width=clamp(spatial.width,0.,1.);
        note.spatialWidth=width;
        note.leftActivity=activity_from_rms(leftRms,gate,span,exponent);
        note.rightActivity=activity_from_rms(rightRms,gate,span,exponent);
        // Left and right can sound independently, even when each local
        // movement is too small to exceed the global-image hearing gate.
        note.leftLevel=.15*width*pow(note.leftActivity,.65);
        note.rightLevel=.15*width*pow(note.rightActivity,.65);
    }
    if(localEnabled){
        if(microEnabled)
            note.microMix=clamp(micro.voices,0.,1.)*clamp(spatial.width,0.,1.);
        const double contrastExp=.65+2.*clamp(micro.contrast,0.,1.);
        const double microGain=.20*note.microMix/sqrt((double)(kLocalCount)/2.);
        for(int cell=0;cell<kLocalCount;++cell){
            const size_t c=(size_t)(cell);
            const double tileMotion=sqrt(cellEnergy[c])/255.;
            const double activity=activity_from_rms(tileMotion,gate,span,exponent);
            // Maintain the unmodified local history for physical onsets;
            // a slider movement cannot fabricate an image acceleration.
            note.microActivity[c]=activity;
            if(microEnabled){
                double fineMotion=tileMotion;
                if(precisionEnabled && precision.subcell>0.){
                    double strongest=0.;
                    const int bx=(cell%kLocalCols)*(kGridW/kLocalCols)/kDetailW;
                    const int by=(cell/kLocalCols)*(kGridH/kLocalRows)/kDetailH;
                    for(int sy=0;sy<(kGridH/kLocalRows)/kDetailH;++sy)
                    for(int sx=0;sx<(kGridW/kLocalCols)/kDetailW;++sx){
                        const size_t sub=(size_t)(
                            (by+sy)*kDetailCols+bx+sx);
                        strongest=fmax(strongest,subcellEnergy[sub]);
                    }
                    const double peakMotion=sqrt(strongest/kDetailSamples)/255.;
                    // A feature smaller than one 6x9 voice tile becomes audible
                    // without increasing a uniformly moving tile's level.
                    fineMotion=fmax(tileMotion,
                        (1.-precision.subcell)*tileMotion+
                        precision.subcell*.70*peakMotion);
                }
                const double detailedActivity=activity_from_rms(fineMotion,gate,span,exponent);
                note.microLevel[c]=microGain*pow(detailedActivity,contrastExp);
                // Added local impulsiveness uses genuine changing pixels and
                // the existing onset tracker; static contours never excite it.
                const double spectralEdge=clamp(4.*cellContour[c],0.,1.);
                const double click=precisionEnabled?
                    precision.impact*pow(detailedActivity,.8)*
                    (.35+.65*spectralEdge):0.;
                note.microSpark[c]=clamp(
                    clamp(micro.spark,0.,1.)*spectralEdge*pow(activity,.7)
                    +click,0.,1.);
            }
        }
    }
    if(sumWeights>1e-9){
        note.pan=clamp(2.*sumPosition/sumWeights-1.,-.85,.85);
        note.brightness=clamp(brightness/(765.*sumWeights),0.,1.);
        const double total=fmax(1.,red+green+blue);
        const double chroma=clamp((blue+.55*green)/total,0.,1.);
        const double shade=.55*chroma+.45*note.brightness;
        static const int kMinorPentatonic[]={0,3,5,7,10,12,15,17};
        const int step=fmin(7,(int)(shade*8.));
        note.frequency=146.83238396*pow(2.,kMinorPentatonic[step]/12.);
    }
    if(note.spatialWidth>0.){
        const double pitchHeight=clamp(spatial.heightPitch,0.,1.);
        note.leftFrequency=clamp(note.frequency*
            exp2(pitchHeight*(1.-2.*leftHeight)),80.,1600.);
        note.rightFrequency=clamp(note.frequency*
            exp2(pitchHeight*(1.-2.*rightHeight)),80.,1600.);
    }
    if(microEnabled){
        const double spread=clamp(micro.spread,0.,1.);
        const double vertical=spread*(.25+.5*clamp(spatial.heightPitch,0.,1.));
        for(int cell=0;cell<kLocalCount;++cell){
            const int row=cell/kLocalCols,col=cell%kLocalCols;
            const double y=1.-2.*((double)(row)+.5)/kLocalRows;
            const double x=2.*((double)(col)+.5)/kLocalCols-1.;
            const size_t c=(size_t)(cell);
            const double chirp=precisionEnabled?precision.flowPitch*
                (.60*note.microFlowX[c]+.85*note.microFlowY[c]):0.;
            note.microFrequency[c]=clamp(note.frequency*
                exp2(vertical*y+spread*.22*x+chirp),80.,1600.);
        }
    }
    return note;
}

static SoundNote observe(SoundState *s,const SoundSignature *next,const double *u)
{
    InputMix input={2.*u[SOUND_RGB],2.*u[SOUND_LUMINANCE],2.*u[SOUND_CHROMA],2.*u[SOUND_EDGES]};
    Dynamics dynamics={u[SOUND_NOISE_GATE],u[SOUND_IMPACT_CURVE],u[SOUND_ATTACK],u[SOUND_PITCH_KICK]};
    Spatial spatial={u[SOUND_LOCAL_FOCUS],u[SOUND_STEREO_SPLIT],u[SOUND_HEIGHT_PITCH],u[SOUND_LOCAL_HITS]};
    Micro micro={u[SOUND_CELL_VOICES],u[SOUND_HOTSPOT_BIAS],u[SOUND_EDGE_SPARK],u[SOUND_PITCH_SPREAD]};
    Precision precision={u[SOUND_SUBCELL_FOCUS],u[SOUND_FLOW_PITCH],u[SOUND_SHARP_ATTACK],u[SOUND_FLOW_STEREO]};
    SoundNote n=compare(&s->previous,next,sensitivity_gain(u[SOUND_SENSITIVITY]),
                        input,dynamics,spatial,micro,precision);
    double onset=clamp(n.activity-s->previousActivity,0.,1.);
    if(n.activity>0.){
        double sustain=1.-.88*dynamics.attack*(1.-onset);
        n.level=clamp(n.level*sustain*(1.+.7*dynamics.attack*onset),0.,.28);
        n.frequency=clamp(n.frequency*exp2(1.75*dynamics.pitchKick*onset),60.,1600.);
    }
    if(n.spatialWidth>0. && spatial.hits>0.){
        double onsetL=clamp(n.leftActivity-s->previousLeft,0.,1.);
        double onsetR=clamp(n.rightActivity-s->previousRight,0.,1.);
        n.leftLevel=clamp(n.leftLevel*(1.-.65*spatial.hits+1.5*spatial.hits*onsetL),0.,.20);
        n.rightLevel=clamp(n.rightLevel*(1.-.65*spatial.hits+1.5*spatial.hits*onsetR),0.,.20);
    }
    for(int i=0;i<SOUND_CELLS;i++){
        if(n.microMix>0.) n.microSpark[i]*=clamp(n.microActivity[i]-s->previousMicro[i],0.,1.);
        s->previousMicro[i]=n.microActivity[i];
    }
    s->previousActivity=n.activity; s->previousLeft=n.leftActivity; s->previousRight=n.rightActivity;
    s->previous=*next;
    return n;
}

#define TAU 6.2831853071795864769
void sound_reset(SoundState *s)
{
    memset(s,0,sizeof *s);
    s->carrier=s->sidePitch[0]=s->sidePitch[1]=220.;
    s->texture=.5;
    s->note=(SoundNote){.frequency=220.,.brightness=.5,.leftFrequency=220.,.rightFrequency=220.};
    s->held=s->note;
    for(unsigned i=0;i<SOUND_CELLS;++i) {
        s->cellPitch[i]=220.;
        s->cellPhase[i]=TAU*fmod(.6180339887498949*i,1.);
    }
    sound_fx_reset(&s->fx);
}
static double approach(double current,double target,double rise,double fall)
{
    return current+(target-current)*(target>current?rise:fall);
}
static double phase_step(double old,double frequency)
{
    double next=old+TAU*frequency/SOUND_RATE;
    return next>=TAU?next-TAU:next;
}
static int16_t quantize(double sample)
{
    return (int16_t)lround(clamp(sample,-1.,1.)*SOUND_PEAK);
}
void sound_render(SoundState *s,const SoundSettings *settings,
                  const int16_t coeff[3][64],int16_t stereo[2*SOUND_BLOCK])
{
    if(!coeff){
        if(s->inGap){ memset(stereo,0,2*SOUND_BLOCK*sizeof(*stereo)); return; }
        /* A packet gap has no measured motion. End the old signal continuously,
           then start with a fresh detector baseline, including empty delay lines. */
        for(int i=0;i<SOUND_BLOCK;i++){
            double ramp=(SOUND_BLOCK-1-i)/(double)(SOUND_BLOCK-1);
            for(int c=0;c<2;c++) stereo[2*i+c]=quantize(s->lastSample[c]*ramp);
        }
        sound_reset(s); s->inGap=1;
        return;
    }
    s->inGap=0;
    double u[SOUND_CONTROL_COUNT];
    for(unsigned i=0;i<SOUND_CONTROL_COUNT;i++) u[i]=clamp(.01*settings->value[i],0.,1.);
    SoundSignature next=signature(coeff);
    bool changed=s->previous.valid && memcmp(next.rgb,s->previous.rgb,sizeof next.rgb)!=0;
    s->note=observe(s,&next,u);
    /* Only a fresh changing image may excite a note. On a steady image the
       prior voice decays with Sustain. Turning off every input releases it. */
    if(changed || (u[SOUND_RGB]+u[SOUND_LUMINANCE]+u[SOUND_CHROMA]+u[SOUND_EDGES])==0.){
        s->held=s->note;
        s->age=0.;
    }
    const SoundNote *n=&s->held;
    double pitch=pitch_multiplier(u[SOUND_PITCH]),rate=4.6-4.*u[SOUND_SUSTAIN];
    double baseHz=clamp(n->frequency*pitch,60.,1600.);
    double sideHz[]={clamp(n->leftFrequency*pitch,60.,1600.),clamp(n->rightFrequency*pitch,60.,1600.)};
    double sideLevel[]={clamp(n->leftLevel,0.,.20),clamp(n->rightLevel,0.,.20)};
    double localHz[SOUND_CELLS],targetLeft[SOUND_CELLS],targetRight[SOUND_CELLS];
    for(int i=0;i<SOUND_CELLS;++i){
        double x=2.*((double)(i%kLocalCols)+.5)/kLocalCols-1.;
        double pan=clamp(x*n->spatialWidth+.4*clamp(n->microSteer[i],-1.,1.),-.95,.95);
        localHz[i]=clamp(n->microFrequency[i]*pitch,60.,1600.);
        targetLeft[i]=sqrt((1.-pan)*.5); targetRight[i]=sqrt((1.+pan)*.5);
    }
    double decay=exp(-s->age*rate),localDecay=exp(-s->age*(rate+1.4)),sparkDecay=exp(-24.*s->age);
    double step=exp(-rate/SOUND_RATE),localStep=exp(-(rate+1.4)/SOUND_RATE),sparkStep=exp(-24./SOUND_RATE);
    s->age=fmin(120.,s->age+(double)SOUND_BLOCK/SOUND_RATE);
    for(int j=0;j<SOUND_BLOCK;j++) {
        decay*=step; localDecay*=localStep; sparkDecay*=sparkStep;
        s->amplitude=approach(s->amplitude,clamp(n->level,0.,.22)*decay,.0008,.00014);
        s->master+=.003*(u[SOUND_VOLUME]-s->master);
        s->texture+=.002*(u[SOUND_TEXTURE]-s->texture);
        s->carrier+=.00015*(baseHz-s->carrier);
        s->pan+=.00018*(n->pan-s->pan);
        const double ratios[]={1.,1.4983070769,2.002};
        for(int k=0;k<3;k++) s->phase[k]=phase_step(s->phase[k],s->carrier*ratios[k]);
        double body=s->amplitude*((1.-.7*s->texture)*sin(s->phase[0])
                     +.5*s->texture*sin(s->phase[1])+.2*s->texture*sin(s->phase[2]));
        double out[2];
        for(int c=0;c<2;c++){
            s->sidePitch[c]+=.00018*(sideHz[c]-s->sidePitch[c]);
            s->sidePhase[c]=phase_step(s->sidePhase[c],s->sidePitch[c]);
            s->sideAmp[c]=approach(s->sideAmp[c],sideLevel[c]*localDecay,.0013,.00022);
            double side=s->sideAmp[c]*(.85*sin(s->sidePhase[c])+.15*sin(2.*s->sidePhase[c]));
            out[c]=(1.-.4*n->spatialWidth)*body*sqrt((1.+(c?1.:-1.)*s->pan)*.5)
                   +.8*(1.-n->microMix)*side;
        }
        for(int i=0;i<SOUND_CELLS;i++) {
            s->cellEnv[i]=approach(s->cellEnv[i],clamp(n->microLevel[i],0.,.06)*localDecay,.004,.0003);
            s->cellPerc[i]=approach(s->cellPerc[i],.046*n->microMix*n->microSpark[i]*sparkDecay,.016,.0012);
            if(s->cellEnv[i]<1e-7 && s->cellPerc[i]<1e-7) continue;
            s->cellPitch[i]+=.0015*(localHz[i]-s->cellPitch[i]);
            s->cellPhase[i]=phase_step(s->cellPhase[i],s->cellPitch[i]);
            double voice=s->cellEnv[i]*sin(s->cellPhase[i])+s->cellPerc[i]*sin(3.*s->cellPhase[i]);
            s->cellLeft[i]+=.01*(targetLeft[i]-s->cellLeft[i]);
            s->cellRight[i]+=.01*(targetRight[i]-s->cellRight[i]);
            out[0]+=voice*s->cellLeft[i]; out[1]+=voice*s->cellRight[i];
        }
        sound_fx_process(&s->fx,u+SOUND_PING_ECHO,u+SOUND_FAST_GATE,out,s->master);
        for(int c=0;c<2;c++) {
            /* Preserve quiet details inside XY400's 983-count PCM budget.
               Store the shaped sample so a queue gap fades from the last
               exact digital output, without reapplying this nonlinear stage. */
            s->lastSample[c]=tanh(4.*out[c]);
            stereo[2*j+c]=quantize(s->lastSample[c]);
        }
    }
}
