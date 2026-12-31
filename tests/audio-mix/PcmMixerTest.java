package io.github.zensu357.camswap.utils;
public class PcmMixerTest {
    private static int checks;
    private static void check(boolean ok) {
        ++checks;
        if(!ok) throw new AssertionError("mix check " + checks);
    }
    public static void main(String[] args) {
        check(PcmMixer.mix16((short)10000,(short)0)==6000);
        check(PcmMixer.mix16((short)0,(short)10000)==4000);
        check(PcmMixer.mix16((short)10000,(short)10000)==10000);
        check(PcmMixer.mix16(Short.MAX_VALUE,Short.MAX_VALUE)==Short.MAX_VALUE);
        check(PcmMixer.mix16(Short.MIN_VALUE,Short.MIN_VALUE)==Short.MIN_VALUE);
        check(PcmMixer.mix16((short)-10000,(short)10000)==-2000);
        check(PcmMixer.mono((short)0,(short)20000)==10000);
        check(PcmMixer.mono(Short.MIN_VALUE,Short.MIN_VALUE)==Short.MIN_VALUE);
        check(PcmMixer.mix16((short)0,PcmMixer.mono((short)0,(short)20000))==4000);
        byte[] mic = {42, 0x10,0x27, 0x00,0x00, 43};
        PcmMixer.mix16le(mic,1,new short[]{0,10000},2);
        check(mic[0]==42 && mic[5]==43);
        check((short)((mic[1]&255)|((mic[2]&255)<<8))==6000);
        check((short)((mic[3]&255)|((mic[4]&255)<<8))==4000);
        check(Math.abs(PcmMixer.mixFloat(0.5f, 0.25f)-0.4f)<1e-6);
        check(PcmMixer.mixFloat(1f, 1f)==1f);
        check(PcmMixer.mixFloat(-1f, -1f)==-1f);
        PcmMixer.setLevels(80,20);
        check(PcmMixer.mix16((short)10000,(short)0)==8000);
        check(PcmMixer.mix16((short)0,(short)10000)==2000);
        PcmMixer.setLevels(100,100);
        check(PcmMixer.mix16(Short.MAX_VALUE,Short.MAX_VALUE)==32767);
        check(PcmMixer.mixFloat(1,-1)==0);
        PcmMixer.setLevels(0,0);
        check(PcmMixer.mix16((short)123,(short)456)==0);
        System.out.println("Java PcmMixer: " + checks + " checks passed");
    }
}
