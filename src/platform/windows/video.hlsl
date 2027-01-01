cbuffer Settings : register(b0) { float4 outputSize; float4 sourceRect; };
Texture2D<float> luma : register(t0);
Texture2D<float> chromaU : register(t1);
Texture2D<float> chromaV : register(t2);
SamplerState linearClamp : register(s0);
float areaSample(Texture2D<float> plane,float2 center,float2 footprint) {
 uint w,h;plane.GetDimensions(w,h);
 float2 r=max(float2(1,1),min(footprint,float2(16,16)));
 if(all(r<=1)) {
  return plane.SampleLevel(linearClamp,center/float2(w,h),0);
 } else {
  float2 lo=center-r*0.5,hi=center+r*0.5;
  int2 first=int2(floor(lo)),last=int2(ceil(hi))-1,limit=int2(w,h)-1;
  float sum=0;
  [loop] for(int y=first.y;y<=last.y;++y){
   float wy=min(float(y+1),hi.y)-max(float(y),lo.y);
   [loop] for(int x=first.x;x<=last.x;++x){
    float wx=min(float(x+1),hi.x)-max(float(x),lo.x);
    sum+=wx*wy*plane.Load(int3(clamp(int2(x,y),int2(0,0),limit),0));
   }
  }
  return sum/(r.x*r.y);
 }
}
float4 presentI420(float4 at:SV_Position):SV_Target {
 uint w,h;luma.GetDimensions(w,h);
 float2 scale=sourceRect.zw/outputSize.xy;
 float2 pointInSource=sourceRect.xy+at.xy*scale;
 if(any(pointInSource<0)||any(pointInSource>=float2(w,h)))return float4(0,0,0,1);
 // Integrate the pixel footprint before converting YUV, retaining the display matrix.
 float y=(areaSample(luma,pointInSource,scale)*255.0-16.0)/219.0;
 float u=(areaSample(chromaU,pointInSource*0.5,scale*0.5)*255.0-128.0)/224.0;
 float v=(areaSample(chromaV,pointInSource*0.5,scale*0.5)*255.0-128.0)/224.0;
 return float4(saturate(y+u*float3(0,-0.187324273,1.8556)+v*float3(1.5748,-0.468124273,0)),1);
}
float4 videoVertex(uint index:SV_VertexID):SV_Position {
 return float4(index==2?3:-1,index==1?3:-1,0,1);
}
Texture2D<float4> rgb : register(t0);
float4 presentRGB(float4 at:SV_Position):SV_Target {
 // Storage can be larger than the active frame after a resolution change.
 uint w=uint(outputSize.z),h=uint(outputSize.w);
 float2 scale=sourceRect.zw/outputSize.xy;
 float2 samplePoint=sourceRect.xy+at.xy*scale;
 if(any(samplePoint<0)||any(samplePoint>=float2(w,h)))return float4(0,0,0,1);
 float2 r=max(float2(1,1),min(scale,float2(16,16)));
 float2 lo=samplePoint-r*0.5,hi=samplePoint+r*0.5;
 int2 i0=int2(floor(lo)),i1=int2(ceil(hi))-1,limit=int2(w,h)-1;
 int ny=min(i1.y-i0.y+1,17),nx=min(i1.x-i0.x+1,17);
 float3 sum=0;
 [loop] for(int dy=0;dy<ny;++dy){
  int y=i0.y+dy;
  float wy=min(float(y+1),hi.y)-max(float(y),lo.y);
  int cy=clamp(y,0,limit.y);
  [loop] for(int dx=0;dx<nx;++dx){
   int x=i0.x+dx;
   float wx=min(float(x+1),hi.x)-max(float(x),lo.x);
   sum+=wx*wy*rgb.Load(int3(clamp(x,0,limit.x),cy,0)).rgb;
  }
 }
 return float4(sum/(r.x*r.y),1);
}
