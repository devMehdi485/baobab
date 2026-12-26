import pandas as pd,numpy as np,time
r=np.random.default_rng(0);n=600000
d=pd.DataFrame({'id':np.arange(n),'prix':r.normal(50,9,n).round(2),'ville':r.choice(['Paris','Lyon','Lille','Nice'],n),'t':pd.date_range('2025',periods=n,freq='min')})
s=[f"client-{i}-{i*7%1000}" for i in range(300000)];g=d.groupby('ville').prix.rolling(9).mean();time.sleep(40)
