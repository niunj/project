// The regional orthophoto establishes base colour. This local material
// inference adds subpixel variation, not new survey information.
struct TerrainLayers {vec3 albedo;float roughness;float height;float strength;};
TerrainLayers terrainLayers(vec3 base,vec3 grain,float slope,float distance,float footprint) {
    TerrainLayers result=TerrainLayers(base,.86,0.,0.);
    float strength=(1.-smoothstep(34.,145.,distance))*(1.-smoothstep(.22,1.3,footprint));
    if(strength<=0.)return result;
    float luminance=dot(base,vec3(.2126,.7152,.0722));
    float scale=max(.055,luminance);
    float vegetation=smoothstep(.045,.30,(base.g-max(base.r,base.b))/scale);
    float water=smoothstep(.15,.42,(base.b-base.r)/scale)*
                (1.-smoothstep(.02,.13,slope))*(1.-smoothstep(.18,.47,luminance));
    float rock=smoothstep(.13,.46,slope)*(1.-vegetation*.7);
    float paved=(1.-rock)*(1.-vegetation)*(1.-smoothstep(.07,.23,(max(base.r,max(base.g,base.b))-
                  min(base.r,min(base.g,base.b)))/scale));
    float accessible=strength*(1.-water);
    // Metre-scale patches give soil/rock visible variation; the small grain
    // is band-limited by the projected pixel footprint at glancing angles.
    float aggregate=grain.r-.5,coarse=grain.g-.5,gravel=grain.b-.5;
    float variation=coarse*mix(.27,.10,paved)+gravel*mix(.26,.12,vegetation)+aggregate*mix(.16,.32,paved);
    result.albedo=base*(1.+variation*accessible);
    result.roughness=mix(.92,.70,paved*accessible);
    result.height=(gravel*.048+aggregate*.018+coarse*.065)*(1.-.72*paved)*accessible;
    result.strength=accessible;
    return result;
}
