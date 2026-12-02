package de.vw.mib.aid;

import org.dsi.ifc.androidauto2.TrackData;
import org.dsi.ifc.androidauto2.PlaybackInfo;
import org.dsi.ifc.global.ResourceLocator;
import de.vw.mib.bap.mqbab2.generated.audiosd.serializer.CurrentStationInfo_Status;

/** Session-scoped AA metadata; contains no UI geometry or transport assumptions. */
public final class AaMetadata {
    public static final class Session {
        private final long generation;
        private Session(long n){generation=n;}
    }
    private long generation;
    private Session active;
    private String title="",artist="",album="";
    private ResourceLocator artwork;
    private int playback;
    private boolean validTrack;
    public synchronized Session open(){
        clear();active=new Session(++generation);return active;
    }
    public synchronized void close(){active=null;++generation;clear();}
    private void clear(){title="";artist="";album="";artwork=null;playback=0;validTrack=false;}
    private boolean current(Session s){return s!=null&&s==active&&s.generation==generation;}
    private static String text(String s){
        if(s==null)return "";
        if(s.length()>512)s=s.substring(0,512);
        return s;
    }
    public synchronized boolean track(Session s,TrackData data,int validity){
        if(!current(s))return false;
        if(validity!=1||data==null){clear();return true;}
        String next=text(data.title),nextArtist=text(data.artist),nextAlbum=text(data.album);
        if(!title.equals(next)||!artist.equals(nextArtist)||!album.equals(nextAlbum))artwork=null;
        title=next;artist=nextArtist;album=nextAlbum;validTrack=title.trim().length()!=0;
        return true;
    }
    public synchronized boolean cover(Session s,ResourceLocator data,int validity){
        if(!current(s))return false;
        artwork=validity==1&&data!=null?new ResourceLocator(data.id,data.url):null;
        return true;
    }
    public synchronized boolean playback(Session s,PlaybackInfo data,int validity){
        if(!current(s))return false;
        playback=validity==1&&data!=null?data.status:0;return true;
    }
    public synchronized ResourceLocator cover(){
        return active!=null&&validTrack&&artwork!=null?new ResourceLocator(artwork.id,artwork.url):null;
    }
    public synchronized boolean fill(CurrentStationInfo_Status value,int connection){
        if(connection!=3||active==null||!validTrack)return false;
        value.primaryInformation.setContent(title);value.pi_Type=72;value.pi_Id=0;
        value.secondaryInformation.setContent(artist);value.si_Type=artist.length()==0?0:73;
        value.tertiaryInformation.setContent(album);value.ti_Type=album.length()==0?0:74;
        value.quaternaryInformation.setContent("");value.qi_Type=0;
        return true;
    }
    public synchronized int playback(){return playback;}
}
