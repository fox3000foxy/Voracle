import argparse,gzip,sys
from pathlib import Path
import torch
p=argparse.ArgumentParser()
p.add_argument('checkpoint',type=Path);p.add_argument('trainer',type=Path);p.add_argument('output',type=Path)
a=p.parse_args();sys.path.insert(0,str(a.trainer))
import beatrice_trainer as BT
torch.set_num_threads(2)
with gzip.open(a.checkpoint,'rb') as f: ck=torch.load(f,map_location='cpu',weights_only=True)
phone=BT.PhoneExtractor().eval();phone.load_state_dict(ck['phone_extractor']);phone.remove_weight_norm()
pitch=BT.PitchEstimator().eval();pitch.load_state_dict(ck['pitch_estimator'])
count=int(ck["net_g"]["embed_speaker.weight"].shape[0])
assert count>0
h=BT.AttrDict(ck['h']);m=BT.ConverterNetwork(phone,pitch,count,h.pitch_bins,h.hidden_channels,h.vq_topk,h.training_time_vq,h.phone_noise_ratio,h.floor_noise_level).eval();m.load_state_dict(ck['net_g'],strict=False)
a.output.mkdir(parents=True,exist_ok=True)
def put(*ts):
 for t in ts:
  assert torch.isfinite(t).all()
  t.detach().contiguous().numpy().astype('<f4').tofile(f)
def layer(l):
 w=l.standardized_weight() if hasattr(l,'standardized_weight') else l.weight
 put(w,l.bias if l.bias is not None else torch.zeros(w.shape[0]))
with torch.no_grad():
 with open(a.output/'phone.weights','wb') as f:
  for i in range(6):put(getattr(phone.feature_extractor,'conv'+str(i)).weight)
  layer(phone.feature_projection.norm);layer(phone.backbone.embed);layer(phone.backbone.norm)
  for b in phone.backbone.convnext:
   layer(b.attn_norm);put(b.mha.in_proj_weight,b.mha.in_proj_bias);layer(b.mha.out_proj);layer(b.dwconv);layer(b.norm);layer(b.pwconv1);layer(b.pwconv2);put(b.gamma)
  layer(phone.backbone.final_layer_norm);layer(phone.head)
 with open(a.output/'pitch.weights','wb') as f:
  for l in [pitch.instfreq_embed_0,pitch.instfreq_embed_1,pitch.corr_embed_0,pitch.corr_embed_1,pitch.backbone.embed,pitch.backbone.norm]:layer(l)
  for b in pitch.backbone.convnext:
   layer(b.dwconv);layer(b.norm);layer(b.pwconv1);layer(b.pwconv2);put(b.gamma,b.post_scale_weight);put(torch.tensor([b.pre_scale,b.post_scale]))
  layer(pitch.backbone.final_layer_norm);layer(pitch.head)
 v=m.vocoder
 def norm(l):
  if isinstance(l,torch.nn.Identity):put(torch.ones(256),torch.zeros(256))
  else:layer(l)
 def stack(s,i):
  layer(s.embed);norm(s.norm)
  for b in s.convnext:
   if b.use_mha:
    norm(b.attn_norm);layer(b.mha.q_projection);layer(b.mha.out_projection);put(b.mha.kv_projection(m.key_value_speaker_embedding.weight[i].reshape(384,128)))
   layer(b.dwconv);norm(b.norm);layer(b.pwconv1);layer(b.pwconv2);put(getattr(b,'gamma',torch.ones(256)),torch.tensor([float(b.pre_scale),float(b.post_scale*b.post_scale_weight)]))
  norm(s.final_layer_norm)
 for i in range(count):
  with open(a.output/f'vocoder-{i}.weights','wb') as f:
   layer(m.embed_phone);layer(m.embed_pitch_features);put(m.embed_quantized_pitch.weight,m.embed_speaker.weight[i]+m.embed_formant_shift.weight[4])
   for s,l in [(v.prenet,None),(v.ir_generator,v.ir_generator_post),(v.aperiodicity_generator,v.aperiodicity_generator_post),(v.post_filter_generator,v.post_filter_generator_post)]:
    stack(s,i)
    if l is not None:layer(l)
   put(v.ir_window,torch.stack([v.ir_scale,v.aperiodicity_scale,v.post_filter_scale]))
  print('exported',i,flush=True)
