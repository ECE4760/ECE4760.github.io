"""Save reviewed wireless bowling captures. Close Serial Monitor before running."""
import argparse
import csv
import math
import os
from pathlib import Path
import re
import time
import serial

LABELS = ['straight_slow', 'straight_normal', 'straight_fast', 'hook_left', 'hook_right']
KEYS = ['sample_id','requested_label','confirmed_label','predicted_label','predicted_power',
        'predicted_hook','certainty','peak','desired_power','desired_hook','seed','sample_count',
        'start_x','aim_deg','speed_gain','hook_gain','friction','hook_start','randomness'] + [f'feature_{i}' for i in range(13)]
RAW_KEYS = ['sample_index','elapsed_us','ax_mps2','ay_mps2','az_mps2','gx_rads','gy_rads','gz_rads']

def parse_meta(line):
    parts=line.split(',')
    if parts[0]!='COLLECT_META' or len(parts)!=len(KEYS)+1: raise ValueError('Incomplete metadata')
    m=dict(zip(KEYS,parts[1:]))
    if not re.fullmatch(r'[0-9a-f]{8}-[0-9a-f]{8}-[0-9a-f]{8}',m['sample_id']): raise ValueError('Invalid sample id')
    for k in KEYS[1:]:
        if not math.isfinite(float(m[k])): raise ValueError('Nonfinite metadata')
    for k in ['requested_label','confirmed_label','predicted_label']:
        if int(m[k]) not in range(5): raise ValueError('Invalid label')
    if not 20<=int(m['sample_count'])<=300: raise ValueError('Invalid sample count')
    if not 0<=float(m['desired_power'])<=1 or not -1<=float(m['desired_hook'])<=1: raise ValueError('Invalid target')
    return m

def request(device,command,prefix,attempts=4):
    for _ in range(attempts):
        device.write((command+'\n').encode('ascii'))
        deadline=time.monotonic()+2
        while time.monotonic()<deadline:
            line=device.readline().decode('ascii',errors='replace').strip()
            if line.startswith(prefix): return line
            if line.startswith('ERR,'): print(line)
    raise TimeoutError(f'No valid reply to {command}')

def load_counts(folder):
    counts=[0]*5
    for file in (folder/'samples').glob('*.csv'):
        with file.open(newline='') as f:
            rows=list(csv.DictReader(f))
        if not rows or len(rows)!=int(rows[0]['sample_count']): raise ValueError(f'Incomplete saved file: {file}')
        counts[int(rows[0]['confirmed_label'])]+=1
    if any(n>4 for n in counts): raise ValueError('More than four samples per label; use a new output directory')
    return counts

def save_sample(folder,meta,rows):
    """Atomic per-throw CSV is the source of truth; summary can always be rebuilt."""
    folder=Path(folder);samples=folder/'samples';samples.mkdir(parents=True,exist_ok=True)
    path=samples/(meta['sample_id']+'.csv')
    if path.exists():
        with path.open(newline='') as f: existing=list(csv.DictReader(f))
        if len(existing)!=int(meta['sample_count']) or any(existing[0][k]!=meta[k] for k in KEYS):
            raise ValueError('Existing sample differs from retry; refusing to overwrite')
        return path
    if len(rows)!=int(meta['sample_count']): raise ValueError('Missing raw samples')
    previous=-1
    for i,row in enumerate(rows):
        if len(row)!=8 or int(row[0])!=i or not previous<int(row[1])<3000000: raise ValueError('Bad sample order/time')
        if not all(math.isfinite(float(v)) for v in row[2:]): raise ValueError('Nonfinite sensor sample')
        previous=int(row[1])
    temp=path.with_suffix('.tmp')
    with temp.open('w',newline='') as f:
        writer=csv.DictWriter(f,fieldnames=KEYS+['capture_mode','hook_start_units','coordinate_frame','phase']+RAW_KEYS);writer.writeheader()
        for row in rows:
            elapsed=int(row[1]);phase='motion'
            writer.writerow({**meta,'capture_mode':'red_button_hold','hook_start_units':'lane_distance','coordinate_frame':'bias_corrected_training_Xright_Yaway_Zup','phase':phase,**dict(zip(RAW_KEYS,row))})
        f.flush();os.fsync(f.fileno())
    os.replace(temp,path)
    return path

def summary(folder):
    temp=folder/'summary.tmp'
    with temp.open('w',newline='') as out:
        writer=csv.DictWriter(out,fieldnames=KEYS);writer.writeheader()
        for file in sorted((folder/'samples').glob('*.csv')):
            with file.open(newline='') as f: first=next(csv.DictReader(f))
            writer.writerow({k:first[k] for k in KEYS})
        out.flush();os.fsync(out.fileno())
    os.replace(temp,folder/'summary.csv')

def collect(device,folder):
    counts=load_counts(folder)
    previous=max((folder/'samples').glob('*.csv'),key=lambda p:p.stat().st_mtime_ns,default=None)
    if previous:
        with previous.open(newline='') as f: first=next(csv.DictReader(f))
        settings=[first[k] for k in KEYS[12:19]]
        if first.get('hook_start_units')!='lane_distance': settings[5]=str(float(settings[5])*18)
        request(device,'COLLECT_CONFIG '+' '.join(settings),'OK,')
    reply=request(device,'COLLECT '+' '.join(map(str,counts)),'OK,')
    print(reply);print('Use VGA: Hold RED to capture; release to finish; confirm label, adjust trajectory settings, select SAVE.')
    while True:
        line=request(device,'COLLECT_STATUS','COLLECT_')
        if line=='COLLECT_IDLE':
            if sum(load_counts(folder))==20: print('Collection complete.');return
            time.sleep(.25);continue
        try: meta=parse_meta(line)
        except ValueError: continue # truncated USB line: re-request same immutable metadata
        rows=[];token=meta['sample_id'];count=int(meta['sample_count'])
        for i in range(count):
            for retry in range(4):
                line=request(device,f'COLLECT_RAW {token} {i}',f'COLLECT_RAW,{token},{i},')
                row=line.split(',')[2:]
                try:
                    if len(row)==8 and all(math.isfinite(float(v)) for v in row): break
                except ValueError: pass
            else: raise ValueError('Repeated malformed raw row')
            rows.append(row)
        path=save_sample(folder,meta,rows);summary(folder)
        request(device,f'COLLECT_SAVED {token}','OK,saved')
        counts=load_counts(folder)
        print(f'Saved {sum(counts)}/20: {LABELS[int(meta["confirmed_label"])]} -> {path}')
        if sum(counts)==20: print('Collection complete. Model has NOT been retrained yet.');return

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port',required=True)
    parser.add_argument('--output',type=Path,default=Path('data/bowling_wireless'))
    args=parser.parse_args();args.output.mkdir(parents=True,exist_ok=True)
    print('Keep Serial Monitor closed. Connect the ground-station USB port.')
    print('CSV directory:',args.output.resolve())
    if sum(load_counts(args.output))==20:
        print('This folder already has 20 samples. Use --output with a new folder for another session.');return
    while True:
        try:
            with serial.Serial(args.port,115200,timeout=.2,write_timeout=2) as device:
                device.dtr=True;time.sleep(1);collect(device,args.output)
            return
        except (serial.SerialException,TimeoutError) as error:
            print(f'{error}. Reconnecting; accepted CSVs remain saved.');time.sleep(1)

if __name__=='__main__':
    try: main()
    except KeyboardInterrupt: print('\nLogger stopped. Saved samples remain on disk; restart the same command to resume.')
    except (ValueError,OSError) as error: raise SystemExit(f'Collection stopped: {error}')
