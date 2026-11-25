import sigrokdecode as srd


class Decoder(srd.Decoder):
    api_version = 3
    id = 'my_decoder'
    name = 'My decoder'
    longname = 'My decoder template'
    desc = 'Marks every edge of one channel.'
    license = 'gplv2+'
    inputs = ['logic']
    outputs = []
    tags = ['Util']
    channels = (
        {'id': 'data', 'name': 'Data', 'desc': 'Data line'},
    )
    annotations = (
        ('edge', 'Edge'),
    )
    annotation_rows = (
        ('edges', 'Edges', (0,)),
    )

    def __init__(self):
        self.reset()

    def reset(self):
        self.out_ann = None

    def start(self):
        self.out_ann = self.register(srd.OUTPUT_ANN)

    def decode(self):
        while True:
            (level,) = self.wait({0: 'e'})
            self.put(self.samplenum, self.samplenum + 1, self.out_ann,
                     [0, ['Rising' if level else 'Falling', 'R' if level else 'F']])
