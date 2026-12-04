"""Synthetic test audio: drum loops, speech-like babble, laughter, room noise.

Not meant to sound real, only to have the properties the detectors key on:
music is continuous with a steady beat, speech is voiced bursts at an irregular
syllable rate with gaps, laughter is evenly spaced bursts at 4 to 7 per second.
"""
import numpy as np
FS=16000
rng=np.random.default_rng(1)
def drum_loop(bpm, dur, noise=0.01):
    n=int(FS*dur); x=(rng.standard_normal(n)*noise).astype(np.float32)
    per=int(FS*60/bpm); k=np.arange(1600)
    kick=(np.exp(-k/300)*np.sin(2*np.pi*60*k/FS*(1+np.exp(-k/200)))*0.8)
    hat=(rng.standard_normal(400)*np.exp(-np.arange(400)/60)*0.15)
    for i in range(0,n-1600,per):
        x[i:i+1600]+=kick
        j=i+per//2
        if j+400<n: x[j:j+400]+=hat
    # a sustained chord on top, like real music
    t=np.arange(n)/FS
    x+= 0.05*(np.sin(2*np.pi*220*t)+np.sin(2*np.pi*277*t)+np.sin(2*np.pi*330*t))
    return x.astype(np.float32)
def voiced(dur, f0=140, amp=0.3):
    t=np.arange(int(FS*dur))/FS
    w=sum(np.sin(2*np.pi*f0*h*t)/h for h in range(1,12))
    env=np.sin(np.pi*np.linspace(0,1,len(t)))**0.6
    return (w*env*amp/3).astype(np.float32)
def speech(dur, noise=0.003):
    out=[];total=0
    while total<dur:
        syl=rng.uniform(0.08,0.25); gap=rng.uniform(0.02,0.18)
        if rng.random()<0.12: gap+=rng.uniform(0.2,0.5)   # pauses between phrases
        out.append(voiced(syl, f0=rng.uniform(100,180), amp=rng.uniform(0.15,0.4)))
        out.append(np.zeros(int(gap*FS),np.float32)); total+=syl+gap
    x=np.concatenate(out); return x+ (rng.standard_normal(len(x))*noise).astype(np.float32)
def laugh(n_bursts=5, rate=5.0, noise=0.003):
    per=1/rate; out=[]
    for i in range(n_bursts):
        b=voiced(per*0.55, f0=rng.uniform(220,280), amp=0.35*(1-0.08*i))
        out+= [b, np.zeros(int(per*0.45*FS),np.float32)]
    x=np.concatenate(out); return x+(rng.standard_normal(len(x))*noise).astype(np.float32)
def silence(dur, noise=0.003):
    return (rng.standard_normal(int(FS*dur))*noise).astype(np.float32)
