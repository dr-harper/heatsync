// /sniffer — extracted from web_server.cpp as part of Phase C.1 (2026-05-29).

#include "src/web/routes/sniffer.h"
#include "src/web/web_helpers.h"
#include "src/web/ui_styles.h"
#include "src/build/web_assets_gz.h"

namespace routes::sniffer {

static const char SNIFFER_HTML[] PROGMEM =
    UI_HEAD("Bus sniffer — HeatSync")
    R"H(<body><div class='app wide'>
)H"
    UI_BRAND_NAV
    UI_SUBTABS
    R"H(

<h1 class='hero'>Bus sniffer</h1>
<p class='hero-sub'>Every variable the NASA decoder sees, indexed by source address and message number. Use this to identify unknown registers — twiddle the wired remote, watch which row lights up.</p>

<div class='card'>
 <div class='card-title'>
  <span id='samples'>—</span>
  <span class='status'><span class='dot ok'></span><span id='tupleCount'>—</span></span>
 </div>
 <div style='display:flex;gap:.4rem;flex-wrap:wrap;margin-top:.3rem'>
  <label class='toggle' style='font-size:.82rem;color:var(--text-2)'>
   <input type='checkbox' id='hideWellKnown' checked><span class='sw'></span>
   <span style='margin-left:.3rem;display:inline-flex;align-items:center;gap:.3rem'>
    <svg class='ico'><use href='/icons.svg#eye-off'/></svg> Hide well-known
   </span>
  </label>
  <label class='toggle' style='font-size:.82rem;color:var(--text-2);margin-left:1rem'>
   <input type='checkbox' id='hideStatic'><span class='sw'></span>
   <span style='margin-left:.3rem;display:inline-flex;align-items:center;gap:.3rem'>
    <svg class='ico'><use href='/icons.svg#eye-off'/></svg> Only changed-recently
   </span>
  </label>
  <select id='busFilter' style='font-size:.78rem;background:var(--bg);border:1px solid var(--border);color:var(--text);border-radius:6px;padding:.25rem .5rem;margin-left:.5rem'>
   <option value='all'>both buses</option>
   <option value='f1'>F1/F2 only (IDU↔ODU)</option>
   <option value='f3'>F3/F4 only (wired remote)</option>
  </select>
  <button id='paused' class='btn ghost' style='padding:.3rem .65rem;font-size:.75rem;margin-left:auto;display:inline-flex;align-items:center;gap:.35rem'><svg class='ico'><use href='/icons.svg#pause'/></svg>Pause</button>
  <button id='reset' class='btn ghost' style='padding:.3rem .65rem;font-size:.75rem'>Reset highlights</button>
  <button id='copy' class='btn primary' style='padding:.3rem .65rem;font-size:.75rem;display:inline-flex;align-items:center;gap:.35rem'><svg class='ico'><use href='/icons.svg#clipboard'/></svg>Copy snapshot</button>
 </div>
</div>

<div class='card' style='padding:0;overflow:hidden'>
 <div style='overflow-x:auto'>
  <table id='sniffer' style='width:100%;border-collapse:collapse;font-family:var(--mono);font-size:.78rem'>
   <thead style='background:var(--surface);color:var(--text-2);text-align:left;font-weight:500;letter-spacing:.04em'>
    <tr>
     <th style='padding:.55rem .8rem;border-bottom:1px solid var(--border)'>changed</th>
     <th style='padding:.55rem .8rem;border-bottom:1px solid var(--border)'>bus</th>
     <th style='padding:.55rem .8rem;border-bottom:1px solid var(--border)'>source</th>
     <th style='padding:.55rem .8rem;border-bottom:1px solid var(--border)'>msg</th>
     <th style='padding:.55rem .8rem;border-bottom:1px solid var(--border);text-align:right'>value</th>
     <th style='padding:.55rem .8rem;border-bottom:1px solid var(--border);text-align:right'>was</th>
     <th style='padding:.55rem .8rem;border-bottom:1px solid var(--border);text-align:right'>Δ</th>
    </tr>
   </thead>
   <tbody></tbody>
  </table>
 </div>
</div>

<div class='callout muted'>
 <strong>Helping me identify a register?</strong> Hit "Reset highlights", change the value on the wired remote (e.g. heating-curve offset), wait 5 s, then tap "Copy snapshot" and paste it here. The rows that light up will tell us which message number changed.
</div>

</div>
<script src='/sniffer.js'></script></body></html>)H";

static const char SNIFFER_PAGE_JS[] PROGMEM = R"JS(
const $=id=>document.getElementById(id);
let paused=false, baselineAt=Date.now();
// Generated from docs/nasa-codes.md by scripts/generate-known-names.py.
// Hand-curated short labels take priority (matching the originals here);
// the rest are auto-derived friendly names. 386 entries.
const knownNames={
 0x0025:'ad multi tenant no',0x0202:'ad error code1',0x0207:'ad install number indoor',0x0211:'ad install number mcu',
 0x0401:'ad address main',0x0402:'ad address rmc',0x0408:'ad address setup',0x0409:'ad install level all',
 0x040c:'ad install level fan mode',0x040d:'ad install level fan direction',0x040e:'ad install level temp target',0x0448:'ad mcu port setup',
 0x200f:'nm network positinon layer',0x2010:'nm network tracking state',0x4000:'op power',0x4001:'op mode',
 0x4002:'in operation mode real',0x4003:'in operation vent power',0x4004:'in operation vent mode',0x4006:'fan mode',
 0x4007:'in fan mode real',0x4008:'in fan vent mode',0x4011:'swing v',0x4012:'in louver hl part swing',
 0x4028:'in state thermo',0x402e:'in state defrost mode',0x402f:'in mtfc',0x4038:'humidity %',
 0x4046:'in silence',0x4060:'alt mode',0x4065:'DHW power',0x4066:'DHW mode',
 0x4067:'in 3way valve',0x4068:'in solar pump',0x4069:'in thermostat1',0x406a:'in thermostat2',
 0x406c:'in backup heater',0x406d:'in outing mode',0x406e:'in quiet mode',0x406f:'in reference ehs temp',
 0x4070:'in dischage temp control',0x4076:'in room temp sensor',0x407e:'swing h',0x4087:'in booster heater',
 0x4089:'in state water pump',0x408a:'in 2way valve',0x4093:'in fsv 2041',0x4094:'in fsv 2081',
 0x4095:'in fsv 2091',0x4096:'in fsv 2092',0x4097:'in fsv 3011',0x4098:'in fsv 3031',
 0x4099:'in fsv 3041',0x409a:'in fsv 3042',0x409b:'in fsv 3051',0x409c:'in fsv 3061',
 0x409d:'in fsv 3071',0x409e:'in fsv 4011',0x409f:'in fsv 4021',0x40a0:'in fsv 4022',
 0x40a1:'in fsv 4023',0x40a2:'in fsv 4031',0x40a3:'in fsv 4032',0x40a4:'in fsv 5041',
 0x40a5:'in fsv 5042',0x40a6:'in fsv 5043',0x40a7:'in fsv 5051',0x40b4:'in fsv 5061',
 0x40bc:'in state key tag',0x40bd:'in empty room control used',0x40c0:'in fsv 4041',0x40c1:'in fsv 4044',
 0x40c2:'in fsv 4051',0x40c3:'in fsv 4053',0x40c4:'in waterpump pwm value',0x40c5:'in thermostat water heater',
 0x40d5:'in enter room control used',0x40e7:'in chiller waterlaw sensor',0x40f7:'in chiller waterlaw on off',0x4101:'in chiller ext water out input',
 0x4102:'in state flow check',0x4103:'in water valve 1 on off',0x4104:'in water valve 2 on off',0x4105:'in enthalpy control state',
 0x4107:'in fsv 5033',0x4108:'in tdm indoor type',0x410d:'in free cooling state',0x4113:'in 3way valve 2',
 0x4119:'in operation power zone1',0x411a:'in fsv 4061',0x411b:'in fsv 5081',0x411c:'in fsv 5091',
 0x411d:'in fsv 5094',0x411e:'in operation power zone2',0x4123:'in pv contact state',0x4124:'in sg ready mode state',
 0x4125:'in fsv load save',0x4127:'in fsv 2093',0x4128:'in fsv 5022',0x412a:'in fsv 2094',
 0x412d:'in fsv load save',0x4147:'in gas level',0x4149:'in diffuser operation power',0x4201:'target temp',
 0x4203:'in temp room',0x4204:'room temp',0x4205:'eva in',0x4206:'eva out',
 0x4207:'in temp electric heater',0x420b:'in temp discharge',0x4211:'in capacity request',0x4212:'in capacity absolute',
 0x4217:'in eev value real 1',0x4218:'in eev value real 2',0x421b:'in sensor co2 ppm',0x422a:'in temp discharge cool target',
 0x422b:'in temp discharge heat target',0x4235:'DHW target',0x4236:'water inlet',0x4237:'tank temp',
 0x4238:'flow actual',0x4239:'in temp water out2',0x4247:'flow target',0x4248:'water-law target',
 0x424a:'in fsv 1011',0x424b:'in fsv 1012',0x424c:'in fsv 1021',0x424d:'in fsv 1022',
 0x424e:'in fsv 1031',0x424f:'in fsv 1032',0x4250:'in fsv 1041',0x4251:'in fsv 1042',
 0x4252:'in fsv 1051',0x4253:'in fsv 1052',0x4254:'FSV2011 amb max',0x4255:'FSV2012 amb min',
 0x4256:'FSV2021 flow max',0x4257:'FSV2022 flow min',0x4258:'in fsv 2031',0x4259:'in fsv 2032',
 0x425a:'in fsv 2051',0x425b:'in fsv 2052',0x425c:'in fsv 2061',0x425d:'in fsv 2062',
 0x425e:'in fsv 2071',0x425f:'in fsv 2072',0x4260:'in fsv 3021',0x4261:'in fsv 3022',
 0x4262:'in fsv 3023',0x4263:'in fsv 3024',0x4264:'in fsv 3025',0x4265:'in fsv 3026',
 0x4266:'in fsv 3032',0x4267:'in fsv 3033',0x4269:'in fsv 3043',0x426a:'in fsv 3044',
 0x426b:'in fsv 3045',0x426c:'in fsv 3052',0x426d:'in fsv 4012',0x426e:'in fsv 4013',
 0x4270:'in fsv 4024',0x4271:'in fsv 4025',0x4272:'in fsv 4033',0x4273:'in fsv 5011',
 0x4274:'in fsv 5012',0x4275:'in fsv 5013',0x4276:'in fsv 5014',0x4277:'in fsv 5015',
 0x4278:'in fsv 5016',0x4279:'in fsv 5017',0x427a:'in fsv 5018',0x427b:'in fsv 5019',
 0x427c:'in fsv 5021',0x427d:'in fsv 5031',0x427e:'in fsv 5032',0x427f:'water-law',
 0x4286:'in fsv 4042',0x4287:'in fsv 4043',0x4288:'in fsv 4045',0x4289:'in fsv 4046',
 0x428a:'in fsv 4052',0x428c:'in temp mixing valve',0x4297:'ahu panel sa temp',0x4298:'ahu panel sa humidity',
 0x429f:'in fan current rpm suction1',0x42a1:'in fan current rpm suction2',0x42a3:'in fan current rpm suction3',0x42a5:'in temp panel air cool1',
 0x42a6:'in temp panel air cool2',0x42a7:'in temp panel room cool1',0x42a8:'in temp panel room cool2',0x42a9:'in temp panel target cool1',
 0x42aa:'in temp panel target cool2',0x42ab:'in temp panel air heat1',0x42ac:'in temp panel air heat2',0x42ad:'in temp panel room heat1',
 0x42ae:'in temp panel room heat2',0x42af:'in temp panel target heat1',0x42b0:'in temp panel target heat2',0x42b1:'in mcc group module address',
 0x42b2:'in mcc group main',0x42b3:'in mcc module main',0x42c2:'in temp eva2 in',0x42c3:'in temp eva2 out',
 0x42c4:'in chiller phe in p',0x42c5:'in chiller phe out p',0x42ca:'in modulating valve 1',0x42cb:'in modulating valve 2',
 0x42cc:'in modulating fan',0x42cd:'in temp water in2',0x42ce:'in fsv 3046',0x42cf:'in enthalpy sensor output',
 0x42d0:'in ext variable damper output',0x42d1:'in dust sensor pm10 0 value',0x42d2:'in dust sensor pm2 5 value',0x42d3:'in dust sensor pm1 0 value',
 0x42d4:'in temp zone2',0x42d6:'in temp target zone2',0x42d8:'zone1 flow',0x42d9:'zone2 flow',
 0x42db:'in fsv 5082',0x42dc:'in fsv 5083',0x42dd:'in fsv 5092',0x42de:'in fsv 5093',
 0x42e8:'in flow sensor voltage',0x42e9:'in flow sensor calc',0x42ed:'in fsv 3081',0x42ee:'in fsv 3082',
 0x42ef:'in fsv 3083',0x42f0:'in fsv 5023',0x4415:'in auto static pressure',0x4418:'in empty room control data',
 0x441b:'in enter room control data',0x441f:'in eto cool control data',0x4420:'in eto heat control data',0x8000:'out operation service op',
 0x8001:'out operation odu mode',0x8003:'out operation heatcool',0x8010:'out load comp1',0x8011:'out load comp2',
 0x8012:'out load comp3',0x8013:'out load cch1',0x8014:'out load cch2',0x8017:'out load hotgas',
 0x8018:'out load hotgas2',0x8019:'out load liquid',0x801a:'out load 4way',0x801f:'out load maincool',
 0x8020:'out load outeev',0x8021:'out load evi bypass',0x8022:'out load evi sol1',0x8023:'out load evi sol2',
 0x8025:'out load gascharge',0x8026:'out load water',0x8027:'out load pumpout',0x802a:'out load 4way2',
 0x8034:'out load liquidtube',0x8037:'out load accreturn',0x803b:'out load flow switch',0x8046:'out op test op complete',
 0x8049:'out mcu load cool a',0x804a:'out mcu load heat a',0x804b:'out mcu load cool b',0x804c:'out mcu load heat b',
 0x804d:'out mcu load cool c',0x804e:'out mcu load heat c',0x804f:'out mcu load cool d',0x8050:'out mcu load heat d',
 0x8051:'out mcu load cool e',0x8052:'out mcu load heat e',0x8053:'out mcu load cool',0x8054:'out mcu load heat',
 0x8055:'out mcu load liquid',0x8058:'out mcu port0 indoor addr',0x8059:'out mcu port1 indoor addr',0x805a:'out mcu port2 indoor addr',
 0x805b:'out mcu port3 indoor addr',0x805c:'out mcu port4 indoor addr',0x805d:'out mcu port5 indoor addr',0x8061:'out deice step indoor',
 0x808e:'out op check ref step',0x8092:'out install odu count',0x8099:'out control fan num',0x809c:'out check ref result',
 0x809e:'out load cbox cooling fan',0x80a5:'out state backup oper',0x80a6:'out state comp protect oper',0x80af:'out load baseheater',
 0x80b4:'out state accum valve onoff',0x80b8:'out load oil bypass1',0x80b9:'out load oil bypass2',0x80be:'out op a2 currentmode',
 0x80c1:'out load a2a valve',0x80d7:'out load pheheater',0x80d8:'out ehs waterout type',0x8202:'out install comp num',
 0x8204:'outdoor temp',0x8206:'out sensor highpress',0x8208:'out sensor lowpress',0x820a:'out sensor discharge1',
 0x820c:'out sensor discharge2',0x820e:'out sensor discharge3',0x8217:'out sensor ct1',0x8218:'out sensor condout',
 0x821a:'out sensor suction',0x821c:'out sensor doubletube',0x821e:'outcd  sensor eviin',0x8220:'out sensor eviout',
 0x8223:'out control target discharge',0x8226:'out load fanstep1',0x8229:'out load outeev1',0x822a:'out load outeev2',
 0x822b:'out load outeev3',0x822c:'out load outeev4',0x822d:'out load outeev5',0x822e:'out load evieev',
 0x8235:'out error code',0x8236:'out control order cfreq comp1',0x8237:'out control target cfreq comp1',0x8238:'out control cfreq comp1',
 0x823b:'out sensor dclink voltage',0x823d:'out load fanrpm1',0x823e:'out load fanrpm2',0x8254:'out sensor ipm1',
 0x8255:'out sensor ipm2',0x825e:'out sensor temp water',0x825f:'out sensor pipein1',0x8260:'out sensor pipein2',
 0x8261:'out sensor pipein3',0x8262:'out sensor pipein4',0x8263:'out sensor pipein5',0x8264:'out sensor pipeout1',
 0x8265:'out sensor pipeout2',0x8266:'out sensor pipeout3',0x8267:'out sensor pipeout4',0x8268:'out sensor pipeout5',
 0x826b:'out mcu sensor subcooler in',0x826c:'out mcu sensor subcooler out',0x826d:'out mcu subcooler eev',0x826e:'out mcu change over eev1',
 0x826f:'out mcu change over eev2',0x8270:'out mcu change over eev3',0x8271:'out mcu change over eev4',0x8272:'out mcu change over eev5',
 0x8273:'out mcu change over eev6',0x8274:'out control order cfreq comp2',0x8275:'out control target cfreq comp2',0x8276:'out control cfreq comp2',
 0x8277:'out sensor ct2',0x8278:'out sensor oct1',0x827a:'out control dsh1',0x8280:'out sensor top1',
 0x8281:'out sensor top2',0x8287:'out install capa',0x829a:'out sensor suction2 1sec',0x82a8:'out control idu total abscapa',
 0x82af:'out install cond size',0x82b8:'out sensor midpress',0x82bc:'out project code',0x82bd:'out load flux variable valve',
 0x82be:'out sensor control box',0x82bf:'out sensor condout2',0x82c8:'out sensor accum temp',0x82c9:'out sensor engine water temp',
 0x82ca:'out oil bypass valve',0x82cb:'out suction over heat',0x82cc:'out sub cond over heat',0x82cd:'out over cool',
 0x82ce:'out cond over cool',0x82cf:'out engine rpm',0x82d0:'out appearance rpm',0x82d2:'out sub cond eev step',
 0x82db:'out phase current',0x82de:'out sensor evain',0x82df:'out sensor tw1',0x82e0:'out sensor tw2',
 0x82e3:'out product option capa',0x82e7:'out sensor total suction',0x82e8:'out load mcu hr bypass eev',0x82e9:'out sensor pfcm1',
 0x82f5:'out high overload detect',0x82f9:'out sensor suction3 1sec',0x82fc:'out load evi sol eev',0x8405:'out load comp1 running time',
 0x840b:'out auto inspect result0',0x840c:'out auto inspect result1',
 // ── Extension batch (from 70p4z/samsung-nasa-mqtt) — 231 codes not in NASATypes.json
 0x0000:'im master notify',0x0003:'test mode val 1',0x0004:'inspection mode val 2',0x0007:'gather information',
 0x0008:'gather information count',0x000a:'enabledownload',0x000d:'detection type',0x000e:'peak level',
 0x000f:'peak mode',0x0010:'peak control period',0x0011:'power manufacture',0x0012:'power channel1 type',
 0x0013:'power channel2 type',0x0014:'power channel3 type',0x0015:'power channel4 type',0x0016:'power channel5 type',
 0x0017:'power channel6 type',0x0018:'power channel7 type',0x0019:'power channel8 type',0x001a:'power channel1 used',
 0x001b:'power channel2 used',0x001c:'power channel3 used',0x001d:'power channel4 used',0x001e:'power channel5 used',
 0x001f:'power channel6 used',0x0020:'power channel7 used',0x0021:'power channel8 used',0x0023:'standby mode',
 0x0203:'error code2',0x0204:'error code3',0x0205:'error code4',0x0206:'error code5',
 0x0208:'outdoor ervcount',0x0209:'outdoor ehscount',0x0210:'net address',0x0213:'demand sync time',
 0x0214:'peak target demand',0x0217:'pnp net address',0x0403:'random address',0x0406:'all power consumption set',
 0x0407:'all power consumption cumulative',0x0417:'pnp confirm address',0x0418:'pnp random address',0x0419:'pnp setup address',
 0x041c:'power channel1 electric value',0x041d:'power channel2 electric value',0x041e:'power channel3 electric value',0x041f:'power channel4 electric value',
 0x0420:'power channel5 electric value',0x0421:'power channel6 electric value',0x0422:'power channel7 electric value',0x0423:'power channel8 electric value',
 0x0434:'peak ratio current',0x0435:'peak ratio potential',0x0436:'peak total power',0x0437:'peak current target demand',
 0x0438:'peak forcast demand',0x0439:'peak top demand',0x043a:'peak target power',0x043b:'power channel1 pulsevalue',
 0x043c:'power channel2 pulsevalue',0x043d:'power channel3 pulsevalue',0x043e:'power channel4 pulsevalue',0x043f:'power channel5 pulsevalue',
 0x0440:'power channel6 pulsevalue',0x0441:'power channel7 pulsevalue',0x0442:'power channel8 pulsevalue',0x0443:'peak sync time',
 0x0444:'peak current demand',0x0445:'peak real value',0x0604:'pbaoption',0x0613:'simpim sync datetime',
 0x0619:'simpim password',0x2000:'im master',0x2001:'change polar',0x2002:'addressing assign confirm address',
 0x2003:'addressing',0x2006:'change control network status',0x2007:'change set network status',0x2008:'change local network status',
 0x2009:'change module network status',0x200a:'change all network status',0x2017:'commu micom led',0x2018:'commu micom button',
 0x2400:'all layer device count',0x4018:'use wiredremote',0x4019:'in use discage temp',0x401b:'use centual control',
 0x4023:'use spi',0x4024:'use filter warning time',0x4025:'filter clean',0x4027:'filter warning',
 0x403d:'control oaintake',0x403e:'use mds',0x403f:'control mds',0x4040:'use humidification',
 0x4041:'control humidification',0x4042:'control auto clean',0x4043:'control spi',0x4045:'use silence',
 0x4050:'control silenct',0x4052:'in boot state',0x4059:'in',0x405b:'use outer cool',
 0x405c:'control outer cool',0x405d:'use desired humidity',0x405e:'control desired humidity',0x4063:'ehs indoor power',
 0x4064:'ehs indoor opmode',0x406b:'smart grid',0x4085:'in solar pump',0x4086:'test mode enabled',
 0x408b:'dhw operating',0x4090:'outdoor air efficiency',0x40b1:'dhw opmode support',0x40b2:'re 2',
 0x40c7:'ahupanel enthalpy control',0x40c8:'ahupanel duty control',0x40c9:'ahupanel summernight control',0x40ca:'ahupanel co2 control',
 0x40cb:'ahupanel energymanage control',0x40cc:'ahupanel ra smoke dection status',0x40cd:'ahupanel sa fan status',0x40ce:'ahupanel ra fan onoff status',
 0x40cf:'ahupanel error status',0x40d0:'ahupanel heater onoff status',0x40d1:'ahupanel sa fan onoff status',0x40d2:'ahupanel smoke dection control',
 0x4118:'in room temp sensor zone2',0x4129:'in silence level',0x4202:'in temp discharge request',0x4208:'eva inhole temp',
 0x4209:'set discharge',0x420c:'indoor outer temp',0x4219:'indoor current eev3',0x421a:'indoor current eev4',
 0x4220:'indoor aircleanfan current rpm',0x4229:'in model information',0x423a:'in temp room zone1',0x423b:'in gathering nonce',
 0x4246:'in  bitmask test mode',0x4268:'in fsv 3034',0x426f:'in fsv 4014',0x4284:'indoor power consumption',
 0x4290:'ahupanel target humidity',0x4291:'ahupanel oa damper target rate',0x4292:'ahupanel ra temp',0x4293:'ahupanel ra humidity',
 0x4294:'ahupanel ea rate',0x4295:'ahupanel oa temp',0x4296:'ahupanel oa humidity',0x4299:'ahupanel static pressure',
 0x429a:'ahupanel mixing temp',0x429b:'ahupanel mixing rate',0x429c:'ahupanel point status',0x42da:'in temp room zone2',
 0x42f1:'out comp freq rate control',0x4405:'groupcontrol bit1',0x4406:'groupcontrol bit2',0x4407:'groupcontrol bit3',
 0x440f:'error inout',0x4423:'minute since install',0x4424:'minutes active',0x4426:'gen power last minute',
 0x4427:'total gen power',0x4608:'indoor setting min max temp',0x4619:'ehs setting min max temp',0x461a:'ehs fsv setting min max temp',
 0x461c:'ahupanel ahukit address',0x461d:'ahupanel panel option',0x8015:'outdoor cch3 status',0x8016:'outdoor accumulator cch',
 0x8024:'outdoor evi sol3 valve',0x8047:'outdoor serviceoperation',0x8062:'outdoor logical defrost step',0x8065:'outdoor system reset',
 0x8066:'outdoor opmodelimit',0x8081:'outdoor ext cmd operation',0x809d:'outdoor coolonly model',0x80a7:'outdoor dred level',
 0x80ac:'outdoor accum return2 valve',0x80b2:'outdoor ch switch value',0x8200:'outdoor opmode option',0x8210:'outdoor sumptemp',
 0x8222:'outdoor olp temp',0x8227:'outdoor fan step2',0x8228:'outdoor loadingtime',0x822f:'outdoor hreev',
 0x8230:'outdoor running sum capa',0x8231:'outdoor heating percent',0x8233:'outdoor operation capa sum',0x823f:'outdoor control prime unit',
 0x8240:'outdoor odu capa1',0x8241:'outdoor odu capa2',0x8244:'outdoor oil recovery step',0x8245:'outdoor oil balance step',
 0x8247:'outdoor defrost step',0x8248:'outdoor safety start',0x8279:'outdoor oct2',0x827e:'outdoor odu capa3',
 0x827f:'outdoor odu capa4',0x8282:'outdoor top sensor temp3',0x8298:'outdoor cool sum capa',0x829b:'outdoor ct restrict option',
 0x829c:'outdoor compensate cool capa',0x829d:'outdoor compensate heat capa',0x82a3:'outdoor ct3',0x82a4:'outdoor oct3',
 0x82a6:'outdoor fan ipm1 temp',0x82a7:'outdoor fan ipm2 temp',0x82a9:'out control idu total abscapa2',0x82b3:'outdoor dclink2 volt',
 0x82b9:'outdoor fan ct1',0x82ba:'outdoor fan ct2',0x82c0:'outdoor comp3 order hz',0x82c1:'outdoor comp3 target hz',
 0x82c2:'outdoor comp3 run hz',0x82c3:'outdoor dclink3 volt',0x82c4:'outdoor ipm temp3',0x82d3:'outdoor snow level',
 0x82d5:'outdoor upl tp cool',0x82d6:'outdoor upl tp heat',0x82fe:'out sensor water pressure',0x8406:'outdoor comp2 running time',
 0x840e:'outdoor comp3 running time',0x8411:'outdoor control wattmeter 1unit',0x8412:'outdoor control wattmeter 1unit accum',0x8414:'outdoor control wattmeter all unit accum',
 0x8415:'outdoor control wattmeter total sum',0x8416:'outdoor control wattmeter total sum accum',0x8417:'outdoor variable setup info',
};
const ageStr=ms=>{
 if(ms<1500) return 'just now';
 if(ms<60000) return Math.round(ms/1000)+'s';
 if(ms<3600000) return Math.round(ms/60000)+'m';
 return Math.round(ms/3600000)+'h';
};
const fmtVal=v=>{
 if(v===null||v===undefined) return '—';
 if(Number.isInteger(v)) return v.toString();
 return v.toFixed(2);
};
const fmtMsg=m=>'0x'+m.toString(16).padStart(4,'0');
// HTML-escape server-supplied strings before they go into row HTML or
// attribute context. e.source comes from the raw NASA bus (decoder
// builds it from frame bytes); a malformed frame yielding an
// unexpected character would otherwise land inside an onclick=''
// attribute. Same applies to e.name and any other server-interpolated
// string. Cheap; always safe; do it everywhere.
const esc = s => String(s ?? '').replace(/[&<>"']/g,
  c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));

async function refresh(){
 if(paused){ setTimeout(refresh, 1500); return; }
 try{
  const j=await (await fetch('/api/sniffer/recent')).json();
  $('samples').textContent=j.totalSamples.toLocaleString()+' samples';
  $('tupleCount').textContent=j.entries.length+' unique';
  const hideKnown=$('hideWellKnown').checked;
  const onlyChanged=$('hideStatic').checked;
  const busFilter=($('busFilter')?.value)||'all';
  const now=Date.now();
  const rows=j.entries
   .filter(e=>busFilter==='all' || (e.bus||'f1')===busFilter)
   .filter(e=>!(hideKnown && e.wellKnown))
   .filter(e=>!onlyChanged || (e.lastChangedMs && now-baselineAt-e.lastChangedMs<0 ? false : (e.changedSinceBaseline)))
   .sort((a,b)=>b.lastChangedMsAbs - a.lastChangedMsAbs);
  // Stash for the probe modal — opens with the current cached value
  // so the engineer can see "what is it now?" before issuing a probe.
  window.__lastEntries = j.entries;
  const tbody=document.querySelector('#sniffer tbody');
  tbody.innerHTML=rows.map(e=>{
   const sinceCh=now-e.lastChangedMsAbs;
   const recent=sinceCh<5000;
   // Prefer server-side `name` (canonical NASA register names from
   // src/nasa/register_names.h) over the JS knownNames dict. The JS
   // dict stays for the admin/system 0x0xxx frames the server table
   // doesn't curate. Server names are UPPERCASE so they visually
   // distinguish themselves from the lowercase JS-dict labels.
   const name=e.name||knownNames[e.msgNo]||'';
   const nameSafe = esc(name);
   const sourceSafe = esc(e.source);
   const nameHtml=name?` <span style="color:var(--text-3);font-weight:400">${nameSafe}</span>`:'';
   const bg=recent?'background:rgba(34,211,238,.12)':'';
   const delta=e.changes>0?`${e.changes}×`:'';
   // The msgNo cell is clickable — opens the probe modal for read/write
   // on this register. Pairs with the bus-probe shell tool but lives
   // in the browser so an engineer can poke things while watching the
   // sniffer's same row react in real time. e.source / e.name come
   // from the server and ultimately from raw NASA bus bytes — always
   // run them through esc() before HTML/attribute interpolation.
   const busLabel = (e.bus||'f1')==='f3' ? 'F3/F4' : 'F1/F2';
   const busColour = (e.bus||'f1')==='f3' ? 'var(--accent)' : 'var(--text-3)';
   return `<tr style='${bg};transition:background .8s'>
    <td style='padding:.5rem .8rem;border-bottom:1px solid var(--border);color:${recent?'var(--accent)':'var(--text-3)'}'>${ageStr(sinceCh)}</td>
    <td style='padding:.5rem .8rem;border-bottom:1px solid var(--border);font-size:.72rem;color:${busColour}'>${busLabel}</td>
    <td style='padding:.5rem .8rem;border-bottom:1px solid var(--border)'>${sourceSafe}</td>
    <td style='padding:.5rem .8rem;border-bottom:1px solid var(--border);color:var(--text);cursor:pointer'
        title='Click to probe (read/write) this register'
        onclick='openProbe(${e.msgNo}, "${nameSafe}", "${sourceSafe}")'>
      ${fmtMsg(e.msgNo)}${nameHtml}
    </td>
    <td style='padding:.5rem .8rem;border-bottom:1px solid var(--border);text-align:right;font-weight:500'>${fmtVal(e.value)}</td>
    <td style='padding:.5rem .8rem;border-bottom:1px solid var(--border);text-align:right;color:var(--text-3)'>${e.changes>0?fmtVal(e.prevValue):''}</td>
    <td style='padding:.5rem .8rem;border-bottom:1px solid var(--border);text-align:right;color:var(--text-3)'>${delta}</td>
   </tr>`;
  }).join('');
 }catch(e){}
 setTimeout(refresh, 1000);
}
// ─── Probe modal ─────────────────────────────────────────────────────
// Built on demand on first openProbe() — keeps initial DOM small and
// avoids needing the markup hard-coded in the page shell.
let probeModalEl = null;
function buildProbeModal(){
 const wrap = document.createElement('div');
 wrap.id = 'probeModal';
 wrap.style.cssText = 'position:fixed;inset:0;background:rgba(0,0,0,.6);display:none;align-items:center;justify-content:center;z-index:9999';
 wrap.innerHTML = `
  <div style="background:var(--card);border:1px solid var(--border);border-radius:12px;padding:1.25rem;min-width:320px;max-width:480px;width:90vw;color:var(--text)">
   <div style="display:flex;justify-content:space-between;align-items:start;margin-bottom:1rem">
    <div>
     <div style="font-size:1.05rem;font-weight:600" id="probeTitle">Register</div>
     <div style="color:var(--text-3);font-size:.85rem;margin-top:.15rem" id="probeSubtitle"></div>
    </div>
    <button type="button" id="probeClose" aria-label="Close probe dialog" style="background:transparent;border:none;color:var(--text-3);font-size:1.4rem;cursor:pointer;line-height:1">×</button>
   </div>
   <div style="background:var(--bg);border-radius:8px;padding:.75rem 1rem;margin-bottom:1rem;font-family:var(--mono);font-size:.9rem">
    <div>Current value: <span id="probeCurVal" style="color:var(--accent);font-weight:500">—</span></div>
    <div style="color:var(--text-3);margin-top:.3rem" id="probeCurMeta"></div>
   </div>
   <div style="display:flex;gap:.5rem;margin-bottom:1rem">
    <button type="button" id="probeRead" style="flex:1;padding:.5rem .8rem;border:1px solid var(--border);background:var(--bg);color:var(--text);border-radius:6px;cursor:pointer">Re-read</button>
   </div>
   <div style="border-top:1px solid var(--border);padding-top:1rem">
    <div style="font-weight:500;margin-bottom:.5rem">Write</div>
    <div style="display:grid;grid-template-columns:1fr 130px;gap:.5rem;margin-bottom:.5rem">
     <input type="text" id="probeVal" placeholder="value" style="padding:.5rem .7rem;border:1px solid var(--border);background:var(--bg);color:var(--text);border-radius:6px">
     <select id="probeEnc" style="padding:.5rem .4rem;border:1px solid var(--border);background:var(--bg);color:var(--text);border-radius:6px">
      <option value="raw">raw</option>
      <option value="int16x10">int16x10</option>
      <option value="int16">int16</option>
      <option value="u16">u16</option>
      <option value="u8">u8</option>
      <option value="bool">bool</option>
     </select>
    </div>
    <label style="display:flex;align-items:center;gap:.5rem;font-size:.85rem;color:var(--text-3);margin-bottom:.5rem">
     <input type="checkbox" id="probeConfirm"> Yes, I really want to write to the bus
    </label>
    <button type="button" id="probeWrite" class="btn danger" style="width:100%">Write to F1/F2</button>
   </div>
   <div id="probeResult" style="margin-top:.8rem;font-family:var(--mono);font-size:.78rem;color:var(--text-3);white-space:pre-wrap;max-height:140px;overflow:auto"></div>
  </div>`;
 document.body.appendChild(wrap);
 wrap.addEventListener('click',(e)=>{ if(e.target===wrap) closeProbe(); });
 wrap.querySelector('#probeClose').addEventListener('click', closeProbe);
 probeModalEl = wrap;
 return wrap;
}
function closeProbe(){ if(probeModalEl) probeModalEl.style.display='none'; }
function openProbe(msgNo, name, source){
 const m = probeModalEl || buildProbeModal();
 const hex = '0x' + msgNo.toString(16).padStart(4,'0').toUpperCase();
 m.querySelector('#probeTitle').textContent = name || hex;
 m.querySelector('#probeSubtitle').textContent = name ? (hex + ' · last seen on ' + source) : ('last seen on ' + source);
 m.querySelector('#probeCurVal').textContent = '—';
 m.querySelector('#probeCurMeta').textContent = '';
 m.querySelector('#probeVal').value = '';
 m.querySelector('#probeConfirm').checked = false;
 m.querySelector('#probeResult').textContent = '';
 m.style.display = 'flex';
 const e = (window.__lastEntries||[]).find(x => x.msgNo === msgNo);
 if (e) {
  m.querySelector('#probeCurVal').textContent = fmtVal(e.value);
  m.querySelector('#probeCurMeta').textContent = 'samples=' + e.samples + ' · changes=' + e.changes;
 }
 m.querySelector('#probeRead').onclick  = () => doProbe('read',  hex, m);
 m.querySelector('#probeWrite').onclick = () => doProbe('write', hex, m);
}
async function doProbe(op, hex, m){
 const out = m.querySelector('#probeResult');
 const params = new URLSearchParams({ bus:'f1', op, reg:hex });
 if (op === 'write') {
  const v = m.querySelector('#probeVal').value.trim();
  const enc = m.querySelector('#probeEnc').value;
  const conf = m.querySelector('#probeConfirm').checked;
  if (!v) { out.textContent = 'enter a value first'; return; }
  if (!conf) { out.textContent = 'tick the confirm checkbox'; return; }
  params.set('value', v); params.set('encoding', enc); params.set('confirm', '1');
 }
 out.textContent = 'POST /api/bus/probe?' + params.toString() + '\n…';
 try {
  const r = await fetch('/api/bus/probe?' + params.toString(), { method:'POST' });
  const txt = await r.text();
  out.textContent = 'HTTP ' + r.status + '\n' + txt;
  if (r.ok && typeof toast === 'function') toast(op === 'read' ? 'Read sent — watch the sniffer row' : 'Write sent — watch for echo');
 } catch (err) {
  out.textContent = 'fetch failed: ' + err;
 }
}
document.addEventListener('keydown',(e)=>{ if(e.key==='Escape' && probeModalEl && probeModalEl.style.display==='flex') closeProbe(); });

refresh();

$('paused').addEventListener('click',()=>{
 paused=!paused;
 $('paused').innerHTML=paused
  ? `<svg class='ico'><use href='/icons.svg#play'/></svg>Resume`
  : `<svg class='ico'><use href='/icons.svg#pause'/></svg>Pause`;
});
$('reset').addEventListener('click', async()=>{
 await fetch('/api/sniffer/reset',{method:'POST'});
 baselineAt=Date.now();
});
$('copy').addEventListener('click', async()=>{
 const j=await (await fetch('/api/sniffer/recent')).json();
 const now=Date.now();
 const rows=j.entries
  .filter(e=>!e.wellKnown)
  .sort((a,b)=>b.lastChangedMsAbs - a.lastChangedMsAbs)
  .slice(0, 30);
 let txt='HeatSync sniffer snapshot · '+new Date().toISOString()+'\n';
 txt+='samples='+j.totalSamples+' tuples='+j.entries.length+'\n\n';
 txt+='changed   source       msg     name              value      was        Δ\n';
 for(const e of rows){
  const name=(e.name||knownNames[e.msgNo]||'').padEnd(17);
  const ch=ageStr(now-e.lastChangedMsAbs).padEnd(9);
  const src=e.source.padEnd(12);
  const msg=fmtMsg(e.msgNo).padEnd(7);
  const v=fmtVal(e.value).padEnd(10);
  const w=(e.changes>0?fmtVal(e.prevValue):'').padEnd(10);
  txt+=`${ch}${src}${msg}${name}${v} ${w} ${e.changes}×\n`;
 }
 try{
  await navigator.clipboard.writeText(txt);
  $('copy').innerHTML=`<svg class='ico'><use href='/icons.svg#check'/></svg>Copied`;
  setTimeout(()=>$('copy').innerHTML=`<svg class='ico'><use href='/icons.svg#clipboard'/></svg>Copy snapshot`, 1800);
 }catch(e){
  // Clipboard API is gated on a secure context — falls over on HTTP
  // device IPs. Log the full snapshot to the console so power users
  // can grab it from devtools, and surface a toast so non-devs know
  // what happened.
  console.log('[heatsync sniffer snapshot]\n' + txt);
  toast('Clipboard denied — snapshot logged to browser console', {type:'info'});
 }
});
)JS";

void registerRoutes(WebServer &server) {
    server.on("/sniffer", HTTP_GET, [](){
        if (!requireAuth()) return;
        sendHtml(SNIFFER_HTML_GZ, SNIFFER_HTML_GZ_LEN);
    });
    server.on("/sniffer.js", HTTP_GET, [](){
        serveGzippedJs(SNIFFER_PAGE_JS_GZ, SNIFFER_PAGE_JS_GZ_LEN);
    });
}

}   // namespace routes::sniffer
