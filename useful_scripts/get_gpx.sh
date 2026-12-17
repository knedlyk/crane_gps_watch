#!/bin/sh

EPO_FILE=EPO.DAT

#wget -O $EPO_FILE  ftp://user:latitude@69.197.128.19/AGPS/MTK7d.EPO
wget -O $EPO_FILE http://epodownload.mediatek.com/EPO.DAT

rm -rf $EPO_FILE.converted

python epo2-to-epo1.py $EPO_FILE $EPO_FILE.converted --start-date today --sets 28

python epo-info.py $EPO_FILE.converted

crane_gps_watch_client --device /dev/ttyUSB0 --epo $EPO_FILE.converted --split --verbose


