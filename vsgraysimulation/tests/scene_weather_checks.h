#pragma once
inline void sceneWeatherChecks() {
    const auto weather=json{{"initial",{{"preset","clear"},{"wind_azimuth_deg",350}}},
        {"transitions",{{{"at_seconds",10},{"duration_seconds",20},{"state",{{"preset","rain"},{"wind_azimuth_deg",10}}}},
                         {{"at_seconds",40},{"duration_seconds",20},{"state",{{"preset","snow"}}}}}}};
    auto document=definition();document["weather"]=weather;document["utc_origin"]={{"year",2024},{"month",2},{"day",28},{"hours_utc",23.5},{"time_scale",2}};
    auto world=VoxelScene::load(document);const auto before=world->snapshot();
    check(before->weather.sample(0).rain==0&&before->weather.sample(35).rain==6,"weather timeline missed clear/rain endpoints");
    const auto mid=before->weather.sample(20);
    check(mid.rain>0&&mid.rain<6&&(mid.windAzimuth<1e-9||mid.windAzimuth>359.999),"weather wind did not take shortest north crossing");
    const auto p=before->weather.windTravel(20),q=before->weather.windTravel(20.001);
    check(std::abs((q[1]-p[1])/.001-mid.windSpeed)<.002&&std::abs(q[0]-p[0])<.001,"weather airflow was multiplied by current wind instead of integrated");
    check(before->weather.sample(60).snow==2&&before->weather.sample(60).rain==0,"weather did not transition to snow");
    const auto frozen=before->weather.sample(before->timeSeconds());world->advanceTo(100,8);
    check(world->snapshot()==before&&world->snapshot()->weather.sample(0).rain==frozen.rain,"paused weather advanced by wall clock");
    const auto utc=sceneUtc(before->utcOrigin,1800);
    check(utc.year==2024&&utc.month==2&&utc.day==29&&std::abs(utc.hours-.5)<1e-12,"weather UTC leap-day/rate failed");
    const auto back=sceneUtc(before->utcOrigin,-86400);
    check(back.month==2&&back.day==26&&back.hours==23.5,"negative scene UTC failed");
    auto clone=VoxelScene::load(world->checkpoint());
    check(clone->snapshot()->weather.encode()==before->weather.encode()&&clone->snapshot()->utcOrigin==before->utcOrigin,"checkpoint/IPC dropped weather or clock");
    auto invalid=weather;invalid["transitions"][1]["at_seconds"]=20;
    rejects([&]{world->edit(json::array({{{"kind","environment"},{"utc_origin",{{"year",2026},{"month",1},{"day",1},{"hours_utc",0}}},{"weather",invalid}}}),before->revision);},"overlapping weather accepted");
    check(world->snapshot()==before,"failed environment edit partially changed UTC");
    world->edit(json::array({{{"kind","environment"},{"weather",{{"initial",{{"preset","fog"}}}}}}}),before->revision);
    check(world->snapshot()->contentRevision==before->contentRevision&&world->snapshot()->fixedStep==before->fixedStep,"weather edit changed physical resolution/topology");
    world->setPaused(false);world->advanceTo(.02,1);
    check(world->snapshot()->tick==1&&world->snapshot()->weather.sample(.02).visibility==220,"weather step/checkpoint cadence differs");
    for(const auto& name:{"clear","fair_clouds","cloudy","overcast","storm_clouds","thunderstorm","twilight_clouds",
                         "light_rain","rain","moderate_rain","heavy_rain","light_snow","snow","moderate_snow","heavy_snow","fog"}) {
        const auto state=SceneWeather::preset(name);check(std::isfinite(state.visibility)&&state.cloudTop>state.cloudBase,"invalid weather preset");
    }
    const auto thunder=SceneWeather::load({{"initial",{{"preset","heavy_rain"}}},
        {"transitions",{{{"at_seconds",10},{"duration_seconds",20},{"state",{{"preset","thunderstorm"}}}}}}});
    check(thunder.sample(0).lightningActivity==0.&&thunder.sample(20).lightningActivity==.5&&
        thunder.sample(30).lightningActivity==1.&&thunder.sample(30).cloudTop>thunder.sample(0).cloudTop&&
        SceneWeather::load(thunder.encode()).sample(20).lightningActivity==.5,"storm weather interpolation did not round trip");
    for(const auto& family:{std::array<const char*,3>{"light_rain","moderate_rain","heavy_rain"},
                           std::array<const char*,3>{"light_snow","moderate_snow","heavy_snow"}}){
        const auto light=SceneWeather::preset(family[0]),medium=SceneWeather::preset(family[1]),heavy=SceneWeather::preset(family[2]);
        check(light.precipitation()<medium.precipitation()&&medium.precipitation()<heavy.precipitation()&&
              light.visibility>medium.visibility&&medium.visibility>heavy.visibility,"precipitation tiers are visually degenerate");
    }
    auto water=VoxelOcean::load(json::object());
    for(int level=0;level<=8;++level){
        auto config=water->encode();applySeaWindPreset(config,level,120.);
        const auto sea=VoxelOcean::load(config);
        const auto expected=seaWindPreset(level);
        check(sea->windSpeed==expected.windSpeed&&sea->waveHeight==expected.waveHeight&&
              sea->windAzimuth==120.&&sea->harmonics.empty()==(level==0),"sea preset did not regenerate its physical waves");
        if(level>0)check(expected.windSpeed>seaWindPreset(level-1).windSpeed&&expected.waveHeight>seaWindPreset(level-1).waveHeight,
                         "sea presets did not increase wind and waves");
    }
    rejects([&]{SceneWeather::load({{"initial",{{"preset","snwo"}}}});},"unknown weather preset silently accepted");
    rejects([&]{SceneWeather::load({{"initial",{{"rain_mm_h",-1}}}});},"negative rain accepted");
    rejects([&]{SceneWeather::load({{"initial",{{"cloud_base_m",4000},{"cloud_top_m",3000}}}});},"inverted clouds accepted");
    const auto deposits=SceneWeather::load({{"surface_accumulation",true},
        {"initial",{{"rain_mm_h",36},{"temperature_k",276}}},
        {"transitions",{
            {{"at_seconds",120},{"duration_seconds",0},{"state",{{"preset","clear"}}}},
            {{"at_seconds",1800},{"duration_seconds",120},{"state",{{"snow_water_mm_h",6},{"temperature_k",266}}}},
            {{"at_seconds",5400},{"duration_seconds",120},{"state",{{"temperature_k",293.15}}}}
        }}});
    const auto rainEnd=deposits.surface(120),rained=deposits.surface(121),dried=deposits.surface(1700);
    check(rainEnd.liquidWaterMm>1.&&rained.wetness>.5&&deposits.sample(121).rain==0.&&dried.wetness<rained.wetness*.33,
        "ground rain did not accumulate, persist past clearing and then drain");
    const auto snowy=deposits.surface(5399),warming=deposits.surface(6000),thawed=deposits.surface(43000);
    check(snowy.snowWaterEquivalentMm>5.&&warming.snowCover<snowy.snowCover&&warming.liquidWaterMm>.2&&
        thawed.snowCover<1.e-6&&thawed.wetness<1.e-7,"snow did not settle, melt into water and drain");
    const auto restored=SceneWeather::load(deposits.encode());
    check(restored.surface(3456.7).snowWaterEquivalentMm==deposits.surface(3456.7).snowWaterEquivalentMm&&
        restored.surface(120).liquidWaterMm==rainEnd.liquidWaterMm,"weather preview depends on evaluation order or checkpoint");
    const json deluge={{"rain_mm_h",120},{"temperature_k",278},{"relative_humidity",1.}};
    const json dry={{"temperature_k",299},{"wind_speed_mps",12},{"relative_humidity",.35}};
    const auto overflow=SceneWeather::load({{"surface_accumulation",true},{"initial",deluge},
        {"transitions",{{{"at_seconds",720},{"duration_seconds",0},{"state",dry}}}}});
    const auto splitOverflow=SceneWeather::load({{"surface_accumulation",true},{"initial",deluge},
        {"transitions",{{{"at_seconds",32},{"duration_seconds",0},{"state",deluge}},
                         {{"at_seconds",720},{"duration_seconds",0},{"state",dry}},
                         {{"at_seconds",900},{"duration_seconds",0},{"state",dry}}}}});
    check(overflow.surface(720).liquidWaterMm>3.&&overflow.surface(720).liquidWaterMm<8.&&
        overflow.surface(1320).liquidWaterMm<1.25&&
        std::abs(splitOverflow.surface(1320).liquidWaterMm-overflow.surface(1320).liquidWaterMm)<1.e-12,
        "pond overflow and film drying did not agree across constant weather intervals");
    const auto humidDrying=SceneWeather::load({{"surface_accumulation",true},
        {"initial",{{"surface_wetness",.75},{"temperature_k",299},{"wind_speed_mps",12},{"relative_humidity",1.}}}});
    const auto warmDrying=SceneWeather::load({{"surface_accumulation",true},
        {"initial",{{"surface_wetness",.75},{"temperature_k",299},{"wind_speed_mps",12},{"relative_humidity",.35}}}});
    check(humidDrying.surface(600).liquidWaterMm>warmDrying.surface(600).liquidWaterMm*1.5,
        "warm dry wind failed to accelerate retained film evaporation");
    const auto thawWithRain=SceneWeather::load({{"surface_accumulation",true},
        {"initial",{{"snow_cover",.9},{"temperature_k",280},{"overcast",1.},{"rain_mm_h",12}}}});
    const auto thawInAir=SceneWeather::load({{"surface_accumulation",true},
        {"initial",{{"snow_cover",.9},{"temperature_k",280},{"overcast",1.}}}});
    const auto warmSnow=thawWithRain.surface(3600),naturalThaw=thawInAir.surface(3600);
    check(warmSnow.snowWaterEquivalentMm>=0.&&warmSnow.snowWaterEquivalentMm<naturalThaw.snowWaterEquivalentMm-.8&&
        warmSnow.liquidWaterMm>naturalThaw.liquidWaterMm&&thawWithRain.surface(86400).snowWaterEquivalentMm==0.,
        "warm rain heat did not accelerate melting or exhausted snow regrew");
    check(SceneWeather::load(weather).surface(60).snowCover==SceneWeather::load(weather).sample(60).snowCover,
        "legacy authored surface weather was changed");
    check(!SceneWeather::encodeState(SceneWeather::preset("clear")).contains("lightning_activity"),
        "ordinary weather introduced a new mandatory checkpoint field");
    std::cout<<"PASS: unified scene weather transitions, UTC rollover, pause/step, atomic edit and checkpoint/IPC persistence\n";
}
