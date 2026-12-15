// Passive aggregation tests, not evidence of native firing/physics or GPU work.
static void CasingDiagnostic() {
    namespace d=renderer_clean::casing_diag;
    CHECK(!d::Active());
    CHECK(!d::Capture(Stamp(1)));
    d::Configure(true,false);CHECK(!d::Active());
    d::Configure(true,true);CHECK(d::Active());
    d::BeginMap("game/test",10,100,true);CHECK(d::Phase("machinegun"));
    CHECK(!d::Phase("not_a_phase"));
    d::GameBegin();d::Shot("weapon_machinegun",11,116,1);
    d::Brass(7,123,"weapon_machinegun","debris_brass","brass.md5mesh","loaded_brass",999999,11,116);
    d::Launched(7,123,999999);d::Update(7,123,66,false);
    d::Brass(8,124,"weapon_machinegun","debris_brass","brass.md5mesh","loaded_brass",999999,11,116);
    d::Update(8,124,22,true);
    d::AddTime(d::TimerKind::Physics,7,123,40);
    d::AddTime(d::TimerKind::Physics,9,125,60);
    d::AddTime(d::TimerKind::BrassSpawn,-1,0,30);d::GameEnd(11,116,true,200);
    auto s=d::Capture(Stamp(5));CHECK(s && s->live==2 && s->resting==1 && s->window==1 && s->fromMapStart);
    const InstanceHandle a{1,66,3},b{1,22,8};
    d::Member(*s,a,Mesh());d::Member(*s,b,Mesh());d::Member(*s,{1,77,1},Mesh(2));
    CHECK(s->members.size()==2 && s->sources.size()==1 && s->selected==2);
    CHECK(s->Contains(a) && s->Contains(b) && !s->Contains({1,66,4}));
    d::GpuSample g;g.serial=9;g.bridgeProfile=true;g.casingInstances=2;g.casingUniqueBlas=1;g.descriptorSets=32;
    d::Submitted(*s,g);
    d::Unpresent(7,123);auto hidden=d::Capture(Stamp(6));d::Member(*hidden,{1,66,4},Mesh());
    CHECK(hidden->members.empty() && hidden->live==2 && s->Contains(a));
    d::Update(7,123,66,false);
    d::Remove(7,122);auto unchanged=d::Capture(Stamp(6));CHECK(unchanged->live==2);
    d::Remove(7,123);d::Brass(7,126,"weapon_machinegun","debris_brass","brass.md5mesh","loaded_brass",999999,12,400);
    auto reuse=d::Capture(Stamp(7));d::Member(*reuse,a,Mesh());CHECK(reuse->members.empty());
    CHECK(s->Contains(a)); // The prior as-of-view snapshot stays immutable.
    d::Update(7,126,66,true);d::GameBegin();d::GameEnd(13,700,true,300);
    auto resting=d::Capture(Stamp(8));CHECK(resting->window==4 && resting->resting==2);
    g.serial=10;d::Submitted(*resting,g);
    CHECK(d::Phase("rest"));
    // No spawn/update/game tick/publication after the marker: existing stationary
    // casings must still seed both peaks in the immediately requested report.
    const auto stationaryReport=d::Report();
    const auto restPhase=stationaryReport.find("\"label\":\"rest\"");
    CHECK(restPhase!=std::string::npos);
    CHECK(stationaryReport.substr(restPhase).find("\"peak_live\":2,\"peak_resting\":2")!=std::string::npos);
    d::BeginMap("game/reload",1,0,false);d::Submitted(*s,g); // Late root cannot contaminate the new epoch.
    const auto report=d::Report();
    CHECK(report.find("\"physics_ns\":100")!=std::string::npos);
    CHECK(report.find("\"casing_physics_ns\":40")!=std::string::npos);
    CHECK(report.find("\"source_keys\":[[7,1,1]]")!=std::string::npos);
    CHECK(report.find("\"loaded_fuse\":999999")!=std::string::npos);
    CHECK(report.find("\"late_epoch_roots\":1")!=std::string::npos);
    std::cout<<"CASING_REPORT "<<report;
    // Saturation is diagnostic incompleteness, never an admission/game error.
    d::Brass(int(d::EntityCapacity),1,"w","d","m","m",1,1,0);
    auto incomplete=d::Capture(Stamp(10));CHECK(incomplete && !incomplete->complete);
    d::EndMap();d::Configure(false,true);CHECK(!d::Active() && !d::Capture(Stamp(9)));
    // Narrow CPU observer overhead only; no native model/material work or GPU.
    d::Configure(true,true);d::BeginMap("benchmark",0,0,true);
    for(unsigned i=0;i<32;++i){
      d::Brass(int(i),int(100+i),"w","d","m","m",999999,0,0);
      d::Update(int(i),int(100+i),int(100+i),false);
    }
    const auto start=std::chrono::steady_clock::now();
    for(unsigned n=0;n<100;++n){auto sample=d::Capture(Stamp(20+n));CHECK(bool(sample));
      for(unsigned i=0;i<4000;++i)d::Member(*sample,{1,i,1},Mesh());
      CHECK(sample->selected==32 && sample->sources.size()==1);
    }
    const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
    std::cout<<"CASING_BENCH capture_4000_members_32_casings_mean_ns="<<elapsed/100<<'\n';
    for(unsigned i=0;i<d::PhaseCapacity;++i)d::Phase("idle");
    CHECK(!d::Phase("idle"));
    d::BeginMap("after_phase_capacity",0,0,true);CHECK(!d::Capture(Stamp(200)));
    d::Configure(false,true);
}
