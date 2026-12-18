import csv
import importlib.util
from pathlib import Path
import tempfile
import unittest
spec=importlib.util.spec_from_file_location('logger',Path(__file__).resolve().parents[1]/'tools/collect_bowling_wireless.py')
logger=importlib.util.module_from_spec(spec);spec.loader.exec_module(logger)
class LoggerTests(unittest.TestCase):
    def meta(self):
        m=dict.fromkeys(logger.KEYS,'0');m.update(sample_id='00000001-00000002-00000003',sample_count='150',desired_power='.5')
        return logger.parse_meta('COLLECT_META,'+','.join(m[k] for k in logger.KEYS))
    def rows(self): return [[str(i),str(i*10000),'1','2','9.8','.1','.2','.3'] for i in range(150)]
    def test_atomic_save_resume_and_duplicate(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);m=self.meta();rows=self.rows()
            p=logger.save_sample(root,m,rows);original=p.read_bytes()
            with p.open(newline='') as f:
                saved=list(csv.DictReader(f))
            self.assertTrue(all(r['phase']=='motion' and r['capture_mode']=='red_button_hold' for r in saved))
            logger.save_sample(root,m,rows);self.assertEqual(p.read_bytes(),original)
            self.assertEqual(logger.load_counts(root),[1,0,0,0,0]);logger.summary(root)
            with (root/'summary.csv').open() as f:self.assertEqual(len(list(csv.DictReader(f))),1)
            self.assertFalse(list((root/'samples').glob('*.tmp')))
            m['desired_power']='.7'
            with self.assertRaises(ValueError):logger.save_sample(root,m,rows)
    def test_incomplete_capture_not_saved(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            with self.assertRaises(ValueError):logger.save_sample(root,self.meta(),self.rows()[:-1])
            rows=self.rows();rows[1][1]='0'
            with self.assertRaises(ValueError):logger.save_sample(root,self.meta(),rows)
            self.assertFalse(list((root/'samples').glob('*.csv')))
    def test_logger_protocol_saves_before_ack(self):
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);meta=self.meta();rows=self.rows();owner=self
            class Device:
                response=b''
                saved=False
                def write(self,data):
                    command=data.decode().strip()
                    if command.startswith('COLLECT '): self.response=b'OK,Collection started\n'
                    elif command=='COLLECT_STATUS': self.response=('COLLECT_META,'+','.join(meta[k] for k in logger.KEYS)+'\n').encode()
                    elif command.startswith('COLLECT_RAW '):
                        i=int(command.split()[-1]);self.response=('COLLECT_RAW,'+meta['sample_id']+','+','.join(rows[i])+'\n').encode()
                    elif command.startswith('COLLECT_SAVED '):
                        owner.assertTrue((root/'samples'/(meta['sample_id']+'.csv')).exists())
                        owner.assertTrue((root/'summary.csv').exists())
                        self.saved=True;self.response=b'OK,saved\n'
                def readline(self): result=self.response;self.response=b'';return result
            device=Device()
            with patch.object(logger,'load_counts',side_effect=[[0]*5,[4]*5]): logger.collect(device,root)
            self.assertTrue(device.saved)
    def test_bad_metadata(self):
        with self.assertRaises(ValueError):logger.parse_meta('COLLECT_META,partial')
        m=self.meta();m['desired_hook']='nan'
        with self.assertRaises(ValueError):logger.parse_meta('COLLECT_META,'+','.join(m[k] for k in logger.KEYS))
if __name__=='__main__':unittest.main()
