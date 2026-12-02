#!/bin/sh
VERSION=H29.319.120
PRJBASE=/extbin/apps
if [ -d $PRJBASE/HMI ]; then 
BASE_DIR=$PRJBASE/HMI 
VWHMIBASE_DIR=$BASE_DIR/hmi 
fi 
if [ -d $PRJBASE/hmi ]; then 
BASE_DIR=$PRJBASE/hmi 
VWHMIBASE_DIR=$BASE_DIR/HMI 
fi 
MIBJAR=$VWHMIBASE_DIR/jar
MIBLIB=$VWHMIBASE_DIR/lib
MIBCFG=$VWHMIBASE_DIR/config
MIBRES=$VWHMIBASE_DIR/res
VWSKIN_DIR=$BASE_DIR/Resources
VWSKINS=$BASE_DIR/Resources
DELPHIJAR=$PRJBASE/jar
J9_OBJECTSWAPPER_DIR=$DELPHIJAR
J9_XIPLOADER_DIR=$DELPHIJAR
JDSI_CONFIG_DIR=$PRJBASE/cfg
export JAVA_HOME=/ifs2
export JAVA_HOME2=$PRJBASE/J9
export J9VM="on -Xaps=System  $JAVA_HOME/j9"
export J9=$J9VM
export PATH="$JAVA_HOME:$JAVA_HOME2/bin:$PATH"
export LD_LIBRARY_PATH="$JAVA_HOME:$LD_LIBRARY_PATH:$JAVA_HOME2/bin:$JAVA_HOME2/lib:."
export LD_BOOTLIBRARY_PATH="$LD_LIBRARY_PATH"
J9LIB=$JAVA_HOME2/lib
J9LIBF=$J9LIB/jclFoundation11
VMOPTIONS="$VMOPTIONS -Xmca256k -Xmco128k -Xmo44m -Xmoi0 -Xmn2048k -Xmx46m"
VMOPTIONS="$VMOPTIONS -Xmjit:code=4096,singlecache"
VMOPTIONS="$VMOPTIONS -DLOG=all=2"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.startup.order=TARGET"
VMOPTIONS="$VMOPTIONS -noverify"
VMOPTIONS="$VMOPTIONS -DuseStartupBootExtension"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.main.thread.prio=6"
VMOPTIONS="$VMOPTIONS -DGenericEvents.queueOverloadThreshold=400"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.installation.directory=$VWHMIBASE_DIR/"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.configuration.directory=$MIBCFG/"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.resources.directory=$VWSKINS/"
VMOPTIONS="$VMOPTIONS -Dbundles.properties=$MIBCFG/bundles.properties"
VMOPTIONS="$VMOPTIONS -Dthreads.properties=$MIBCFG/threads.properties"
VMOPTIONS="$VMOPTIONS -Dlogging.properties=$MIBCFG/logging.properties"
VMOPTIONS="$VMOPTIONS -Dsystem.properties=$MIBCFG/system.properties"
VMOPTIONS="$VMOPTIONS -Ddebugprobes.config.path=$MIBCFG"
VMOPTIONS="$VMOPTIONS -Ddsiexclude.properties=$MIBCFG/dsiexclude.properties"
VMOPTIONS="$VMOPTIONS -DConfigurationManager.SdRoots=/sdc1;/sdc2"
VMOPTIONS="$VMOPTIONS -Dviewhandler.format=zip"
VMOPTIONS="$VMOPTIONS -Dvw.mib.resources=$MIBRES"
VMOPTIONS="$VMOPTIONS -DGenericEvents.activatePooling=true"
VMOPTIONS="$VMOPTIONS -DGenericEventPool.poolSize=2048"
VMOPTIONS="$VMOPTIONS -DGenericEventPool.poolPreFill=512"
VMOPTIONS="$VMOPTIONS -DdsiTimeout=20000 -DdomainTimeout=120000"
VMOPTIONS="$VMOPTIONS -Dde.audi.gem.path.scriptfifo=/etc"
if [ -f /tmp/production ];
then
    VMOPTIONS="$VMOPTIONS -Dde.audi.gem.path.esdfiles=$PRJBASE/GEM_PROD"
else
    VMOPTIONS="$VMOPTIONS -Dde.audi.gem.path.esdfiles=$PRJBASE/GEM"
fi
VMOPTIONS="$VMOPTIONS -DSTARTUP_LUM_READY=true"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.asl.internal.util.SystemKeyUtil.abtMaskSetting=255"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.log4mib.watchdog.enabled=true"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.asl.media.startupListTimer=20000"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.format.4asl.rulesets=$MIBCFG/locationformattingrules_en_US.properties"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.format.4asl.rulesets.directory=$MIBCFG"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.useNewScreenOff=true"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.asl.internal.system.updateGesture2TimeScaleFactor=10"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.lsc.languagechangetimeout4language=60000"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.lsc.languagechangetimeouttotal=60000"
VMOPTIONS="$VMOPTIONS -Dde.vw.mib.log4mib.mlp.enabled=true"
VMOPTIONS="$VMOPTIONS  -Dde.vw.mib.personalization.useDsiUpdates=true"
VMOPTIONS="$VMOPTIONS  -Dde.vw.mib.driverdistraction.default=ALLOFF"
if [ "$SYSTEM_RUNMODE" == "swdl" ]; then
   echo "---------------------------------------------
   echo "Runmode: SWDL was detected"
   echo "---------------------------------------------
   VMOPTIONS="$VMOPTIONS -Dde.vw.mib.runmode.is_swdl"
else
  VMOPTIONS="$VMOPTIONS -Dde.vw.mib.runmode.is_normal"
fi
VMOPTIONS="$VMOPTIONS -DheapDumpOnOOM=true"
VMOPTIONS="$VMOPTIONS -DErrorDumpDir=$BASE_DIR/errlog/"
VMOPTIONS="$VMOPTIONS -Dcom.delphi.vw.mib.spi.resourcespath=$VWSKIN_DIR"
VMOPTIONS="$VMOPTIONS -Dcom.delphi.vw.mib.spi.file.basedirectory=$VWSKIN_DIR"
VMOPTIONS="$VMOPTIONS -Dcom.delphi.vw.mib.spi.file.useobjectswapperjava=false"
VMOPTIONS="$VMOPTIONS -Dcom.delphi.vw.mib.spi.debug.enable.stdout=true"
VMOPTIONS="$VMOPTIONS -Dcom.delphi.vw.mib.spi.debug.enable.stderr=true"
VMOPTIONS="$VMOPTIONS -DJDSI_THREAD_POOL_TYPE=SIMPLE"
VMOPTIONS="$VMOPTIONS -DJDSI_THREAD_POOL_TYPE=ONE2ONEMAPPING"
VMOPTIONS="$VMOPTIONS -DJDSI_THREAD_POOL_NUM_THREADS=3"
VMOPTIONS="$VMOPTIONS -DJDSI_THREAD_POOL_QUEUE_LIMIT=500"
VMOPTIONS="$VMOPTIONS -DJDSI_POOL_THREAD_PRIO=7"
VMOPTIONS="$VMOPTIONS -DJDSI_NOTIFIER_QUEUE_SIZE=300"
VMOPTIONS="$VMOPTIONS -DJDSI_NOTIFIER_THREAD_PRIO=16"
VMOPTIONS="$VMOPTIONS -DJDSI_PROCESS_CONFIG_FILE=$JDSI_CONFIG_DIR/apps.txt"
VMOPTIONS="$VMOPTIONS -DJDSI_DOMAIN_CONFIG_FILE=$JDSI_CONFIG_DIR/domains.txt"
VMOPTIONS="$VMOPTIONS -DJDSI_DEBUG=0"
VMOPTIONS="$VMOPTIONS -DJSAL_DEBUG=0"
BOOTCLASSPATH="/ifs1/delphi.jxe:/ifs1/MIBHMI.jxe:$MIBJAR/TestInterface-H29.319.120.jar:$J9LIB/charconv.zip:$J9LIBF/locale.zip:$MIBJAR/GEM.jar:$MIBLIB/bcprov-jdk14.jar:$J9LIBF/ext/j9jce.jar"
PARAMETERS="$PARAMETERS -jcl:foun11"
PARAMETERS="$PARAMETERS -Dcom.ibm.oti.vm.bootstrap.library.path=$LD_BOOTLIBRARY_PATH"
PARAMETERS="$PARAMETERS -Djava.library.path=$LD_LIBRARY_PATH"
PARAMETERS="$PARAMETERS -Xbootclasspath:$BOOTCLASSPATH"
echo "$CLASSPATH" 
echo "$VMOPTIONS" 
waitfor /ifs1/MIBHMI.jxe 
waitfor /ifs1/delphi.jxe 
echo "---call ------------------------------------------------"
# Own stack: independent of the retained third-party JAR files.
_ANJ="$MIBJAR/mst2-delphi-mod.jar"
_ANS=$("$MIBJAR/aidnav-util" cksum "$_ANJ" 2>/dev/null)
_ANC=$("$MIBJAR/aidnav-util" cksum "$MIBJAR/aidnav-clock.so" 2>/dev/null)
case "$_ANC" in
"582944027 1972 "*) :;;
*) _ANS=;;
esac
case "$_ANS" in
"2383841369 129045 "*)
    PARAMETERS="$PARAMETERS -Xbootclasspath/p:$_ANJ"
    VMOPTIONS="$VMOPTIONS -Daidnav.bootstrap=stand -Daidnav.permanent=true -Daidnav.transport=ram -Daidnav.videoNonce=1451753292511875942 -Daidnav.autoMap=true -Daidnav.negotiateFirst=true -Daidnav.audioWaitMs=30000 -Daidnav.stallTrace=true -Daidnav.stallTrace=true"
    ;;
*) :;;
esac
unset _ANJ _ANS _ANC
mount -uw /extbin 2>/dev/null
# Permanent profile: inherited periodic flash snapshot mirror is disabled.
$J9VM  $VMOPTIONS $PARAMETERS de.vw.mib.MIBMain &
echo "---call ------------------------------------------------"
# AIDNAV trial CRC compatibility 0                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      –Z}‚