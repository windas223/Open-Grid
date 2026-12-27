#pragma once
#include "SGMutatorEnsemble.h"
#include "SGVulkanCompute.h"
#include "SGMutatorTraining.h"
namespace sg::mutator {
// Worker-only batch inference; CPU parity checked before accepting GPU output.
class GpuRanker {
    vulkan::Context context;
    bool disabled=false, trainingDisabled=false;
public:
    size_t gpuRows=0,cpuRows=0,trainedRows=0;
    void train(NeuralCommittee& net,int backend,const std::function<bool()>& stop){
        if(backend==2||trainingDisabled||disabled||net.samples.size()<32){if(!stop())net.train();return;}
        for(auto& n:net.networks()){
            if(stop())return;
            if(trainingDisabled){n.train(2);continue;}
            if(n.samples.empty())continue;
            auto w=n.weights(); std::vector<uint32_t> input(417+256*25),output(256*417);
            for(size_t j=0;j<w.size();++j)input[j]=std::bit_cast<uint32_t>(w[j]);
            const size_t count=std::min<size_t>(256,n.samples.size());
            for(size_t i=0;i<count;++i){auto& a=n.samples[n.samples.size()-count+i];for(size_t k=0;k<24;++k)input[417+i*24+k]=std::bit_cast<uint32_t>(a.x[k]);input[417+256*24+i]=std::bit_cast<uint32_t>(a.y);}
            if(!context.evaluateKernel(vulkan::Kernel::mutatorGradient,input,output,4*1024*1024,stop)){trainingDisabled=true;if(!stop())n.train(2);continue;}
            NeuralRanker::Weights sum{};bool ok=true;
            for(size_t i=0;i<count&&ok;++i){auto ref=sampleGradient(w,n.samples[n.samples.size()-count+i]);for(size_t j=0;j<w.size();++j){float v=std::bit_cast<float>(output[i*417+j]);if(!std::isfinite(v)||std::abs(v-ref[j])>.0003f){ok=false;break;}sum[j]+=v;}}
            if(ok&&!stop()){for(size_t j=0;j<w.size();++j)w[j]-=.8f*sum[j]/float(count);ok=n.setWeights(w);if(ok)trainedRows+=count;}
            if(!ok){trainingDisabled=true;if(!stop())n.train(2);}
        }
    }
    std::string status="CPU";
    std::vector<float> rank(const NeuralCommittee& net,const std::vector<NeuralRanker::Features>& xs,int policy,int backend,const std::function<bool()>& stop){
        std::vector<float> result;for(auto& x:xs)result.push_back(net.acquisition(x,policy));
        if(backend==2||disabled||xs.empty()||xs.size()>256||stop()){cpuRows+=xs.size();return result;}
        std::vector<float> mean(xs.size()),sq(xs.size());
        std::vector<uint32_t> input(417+256*24),output(256);
        for(size_t i=0;i<xs.size();++i)for(size_t k=0;k<24;++k)input[417+i*24+k]=std::bit_cast<uint32_t>(xs[i][k]);
        for(auto& n:net.networks()){
            auto w=n.weights();for(size_t i=0;i<w.size();++i)input[i]=std::bit_cast<uint32_t>(w[i]);
            if(!context.evaluateKernel(vulkan::Kernel::mutatorInference,input,output,4*1024*1024,stop)){disabled=true;status="CPU fallback: "+context.info().status;cpuRows+=xs.size();return result;}
            for(size_t i=0;i<xs.size();++i){float v=std::bit_cast<float>(output[i]);if(!std::isfinite(v)||std::abs(v-n.predict(xs[i]))>0.0002f){disabled=true;status="CPU fallback: numerical mismatch";cpuRows+=xs.size();return result;}mean[i]+=v*.25f;sq[i]+=v*v*.25f;}
        }
        for(size_t i=0;i<xs.size();++i)result[i]=mean[i]+(policy==2?1.5f:policy==1?.7f:.15f)*std::sqrt(std::max(0.f,sq[i]-mean[i]*mean[i]))+(policy==2?1.f:policy==1?.35f:.05f)*net.novelty(xs[i]);
        gpuRows+=xs.size();status="Vulkan inference: "+context.info().device;return result;
    }
};
}
