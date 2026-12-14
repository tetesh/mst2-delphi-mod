package aidnav;

import de.vw.mib.bap.mqbab2.common.api.APIFactory;
import de.vw.mib.bap.mqbab2.common.api.APIFactoryInterface;
import de.vw.mib.bap.mqbab2.common.api.car.CarService;
import de.vw.mib.bap.mqbab2.generated.navsd.NavSDMarshaller;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.CompassInfo_Status;
import de.vw.mib.format.FixFormat;

/** Optional FID 16 publication, reached only after NavSD is running. */
final class NavCompass {
 private static final int UNKNOWN=CompassInfo_Status.DIRECTION_SYMBOLIC_NOT_SUPPORTED<<16;

 static int publish(NavSDMarshaller marshal,int last,boolean force){
  int value=UNKNOWN;
  try{value=Heading.read();}
  catch(RuntimeException unavailable){}
  catch(LinkageError unavailable){}
  if(!force&&value==last)return last;
  CompassInfo_Status status=new CompassInfo_Status();
  status.direction_Symbolic=value>>>16;
  status.direction_Angle=value&65535;
  marshal.statusEntity(16,status);
  return value;
 }

 /** Keep provider linkage separate so missing services can publish unknown heading. */
 private static final class Heading {
  static int read(){
   APIFactoryInterface api=APIFactory.getAPIFactory();
   CarService car=api==null?null:api.getCarService();
   int heading=car==null?-1:car.getCarCompassInfoAngle();
   if(heading<0||heading>360)return UNKNOWN;
   int angle=heading%360;
   FixFormat formatter=api.getFixFormatter();
   int symbolic=formatter==null?-1:formatter.cnv2Orientation(angle);
   // The OEM formatter supplies the eight principal directions.
   if(symbolic<0||symbolic>14||(symbolic&1)!=0)return UNKNOWN;
   return (symbolic<<16)|angle;
  }
 }
}
